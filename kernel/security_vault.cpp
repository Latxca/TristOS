// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "security_vault.hpp"
#include "arch/x86_64/idt.hpp"
#include "c_runtime.h"
#include "clock.hpp"
#include "codecs.hpp"
#include "crypto.hpp"
#include "kernel.hpp"
#include "services.hpp"

namespace trist::security {
namespace {

inline constexpr const char* kKeybagPath = "/TristOS/Config/keybag.dat";

struct KeybagBlob {
    uint32_t magic;
    uint32_t version;
    uint32_t iterations;
    uint32_t flags;
    uint8_t salt[16];
    uint8_t nonce[12];
    uint8_t wrapped_fmek[32];
    uint8_t auth_mac[32];
} __attribute__((packed));

Mode g_mode = Mode::BFU;
bool g_screen_locked = true;
bool g_has_keybag = false;
bool g_fmek_present = false;
alignas(16) uint8_t g_fmek[32]{};
uint64_t g_unlock_count = 0;
uint64_t g_purge_count = 0;
uint64_t g_last_entropy_seq = 1;

uint64_t read_tsc() {
    uint32_t lo = 0, hi = 0;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

void gather_entropy(uint8_t* out, size_t len) {
    if (!out || len == 0) return;
    const auto& dt = clock::now();
    uint64_t state = read_tsc() ^
                     (arch::x86_64::uptime_ms_from_pit() * 0x9E3779B97F4A7C15ULL) ^
                     (reinterpret_cast<uintptr_t>(out) * 0xBF58476D1CE4E5B9ULL) ^
                     (static_cast<uint64_t>(dt.second) << 24) ^
                     (static_cast<uint64_t>(dt.minute) << 16) ^
                     (g_last_entropy_seq++ * 0x94D049BB133111EBULL);

    uint8_t seed_buf[64]{};
    for (size_t i = 0; i < 8; ++i) {
        const uint64_t r = trist_c_xorshift64(&state) ^ read_tsc();
        for (size_t b = 0; b < 8; ++b) {
            seed_buf[i * 8 + b] = static_cast<uint8_t>((r >> (b * 8)) & 0xFFu);
        }
    }

    uint8_t digest[32]{};
    trist_sha256(seed_buf, sizeof(seed_buf), digest);
    size_t pos = 0;
    while (pos < len) {
        const size_t take = (len - pos < 32) ? (len - pos) : 32;
        for (size_t i = 0; i < take; ++i) out[pos + i] = digest[i];
        pos += take;
        if (pos < len) {
            uint8_t next_digest[32]{};
            seed_buf[0] ^= static_cast<uint8_t>(pos);
            trist_sha256(digest, sizeof(digest), next_digest);
            for (size_t i = 0; i < 32; ++i) digest[i] = next_digest[i];
            crypto::secure_zero(next_digest, sizeof(next_digest));
        }
    }
    crypto::secure_zero(seed_buf, sizeof(seed_buf));
    crypto::secure_zero(digest, sizeof(digest));
}

bool seal_fmek_to_disk(fs::Volume* vol, const char* password, const uint8_t fmek[32]) {
    if (!vol || !vol->mounted || !password || password[0] == '\0' || !fmek) return false;

    KeybagBlob kb{};
    kb.magic = kKeybagMagic;
    kb.version = 1;
    kb.iterations = kKeybagIterations;
    kb.flags = 1; // ChaCha20-256 + HMAC-SHA256
    gather_entropy(kb.salt, sizeof(kb.salt));
    gather_entropy(kb.nonce, sizeof(kb.nonce));
    for (size_t i = 0; i < 32; ++i) kb.wrapped_fmek[i] = fmek[i];

    uint8_t kek[32]{};
    crypto::derive_kek(password, kb.salt, kb.iterations, kek);

    crypto::ChaCha20 chacha{};
    chacha.init(kek, 1, kb.nonce);
    chacha.crypt(kb.wrapped_fmek, sizeof(kb.wrapped_fmek));
    chacha.wipe();

    trist_hmac_sha256(kek, sizeof(kek),
                      reinterpret_cast<const uint8_t*>(&kb),
                      offsetof(KeybagBlob, auth_mac),
                      kb.auth_mac);
    crypto::secure_zero(kek, sizeof(kek));

    fs::FileHandle* h = nullptr;
    if (fs::open(vol, kKeybagPath,
                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate,
                 &h) != fs::Status::Ok) {
        crypto::secure_zero(&kb, sizeof(kb));
        return false;
    }
    size_t written = 0;
    const fs::Status wst = fs::write(vol, h, sizeof(kb), &kb, &written);
    (void)fs::close(vol, h);
    (void)fs::sync(vol);
    crypto::secure_zero(&kb, sizeof(kb));

    if (wst == fs::Status::Ok && written == sizeof(kb)) {
        g_has_keybag = true;
        return true;
    }
    return false;
}

bool read_keybag(fs::Volume* vol, KeybagBlob* out_kb) {
    if (!vol || !vol->mounted || !out_kb) return false;
    size_t rd = 0;
    if (fs::read_file_bytes(vol, kKeybagPath, 0, sizeof(*out_kb), out_kb, &rd) != fs::Status::Ok) {
        return false;
    }
    return rd == sizeof(*out_kb) && out_kb->magic == kKeybagMagic && out_kb->version == 1;
}

bool starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (s[i] != prefix[i]) return false;
        ++i;
    }
    return true;
}

bool build_full_path(const fs::Volume* vol, const fs::FileRecord* rec, char* out, size_t cap) {
    if (!vol || !rec || !out || cap < 4) return false;
    const fs::FileRecord* chain[16]{};
    size_t depth = 0;
    const fs::FileRecord* cur = rec;
    while (cur != nullptr && cur->inode != fs::kRootInode && depth < 16) {
        chain[depth++] = cur;
        const fs::FileRecord* parent = nullptr;
        for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
            if (vol->records[i].in_use && vol->records[i].inode == cur->parent_inode) {
                parent = &vol->records[i];
                break;
            }
        }
        cur = parent;
    }
    size_t pos = 0;
    out[pos++] = '/';
    for (size_t k = depth; k > 0; --k) {
        const char* nm = chain[k - 1]->name;
        for (size_t j = 0; nm[j] != '\0' && pos + 2 < cap; ++j) {
            out[pos++] = nm[j];
        }
        if (k > 1 && pos + 2 < cap) out[pos++] = '/';
    }
    out[pos] = '\0';
    return true;
}

} // namespace

void init_bfu(fs::Volume* vol) {
    crypto::secure_zero(g_fmek, sizeof(g_fmek));
    g_fmek_present = false;
    g_mode = Mode::BFU;
    g_screen_locked = true;

    KeybagBlob kb{};
    g_has_keybag = read_keybag(vol, &kb);
    crypto::secure_zero(&kb, sizeof(kb));
    services::log_event("securityd", services::EventSeverity::Security,
                        "Initialized BFU mode: FS encryption keys purged from RAM");
}

void purge_keys_to_bfu() {
    crypto::secure_zero(g_fmek, sizeof(g_fmek));
    g_fmek_present = false;
    g_mode = Mode::BFU;
    g_screen_locked = true;
    ++g_purge_count;
    services::log_event("securityd", services::EventSeverity::Security,
                        "FMEK zeroized and purged from RAM -> entered BFU mode");
}

Mode mode() { return g_mode; }
const char* mode_name() { return (g_mode == Mode::AFU) ? "AFU" : "BFU"; }
bool is_bfu() { return g_mode == Mode::BFU || !g_fmek_present; }
bool is_afu() { return g_mode == Mode::AFU && g_fmek_present; }
bool is_screen_locked() { return g_screen_locked; }
bool has_keybag() { return g_has_keybag; }
bool key_present_in_ram() { return g_fmek_present; }
uint64_t unlock_count() { return g_unlock_count; }
uint64_t purge_count() { return g_purge_count; }

bool provision_keybag(fs::Volume* vol, const char* password) {
    if (!vol || !vol->mounted || !password || password[0] == '\0') return false;

    uint8_t new_fmek[32]{};
    gather_entropy(new_fmek, sizeof(new_fmek));
    if (!seal_fmek_to_disk(vol, password, new_fmek)) {
        crypto::secure_zero(new_fmek, sizeof(new_fmek));
        return false;
    }

    for (size_t i = 0; i < 32; ++i) g_fmek[i] = new_fmek[i];
    crypto::secure_zero(new_fmek, sizeof(new_fmek));

    g_fmek_present = true;
    g_mode = Mode::AFU;
    g_screen_locked = false;
    ++g_unlock_count;

    (void)encrypt_user_tree(vol);
    services::log_event("securityd", services::EventSeverity::Security,
                        "Keybag provisioned; FMEK active in RAM (AFU mode)");
    return true;
}

bool unlock_first(fs::Volume* vol, const char* password) {
    if (!vol || !vol->mounted || !password || password[0] == '\0') return false;

    KeybagBlob kb{};
    if (!read_keybag(vol, &kb)) {
        return provision_keybag(vol, password);
    }

    uint8_t kek[32]{};
    crypto::derive_kek(password, kb.salt, kb.iterations, kek);

    uint8_t expected_mac[32]{};
    trist_hmac_sha256(kek, sizeof(kek),
                      reinterpret_cast<const uint8_t*>(&kb),
                      offsetof(KeybagBlob, auth_mac),
                      expected_mac);
    const bool mac_ok = crypto::constant_time_eq(expected_mac, kb.auth_mac, sizeof(expected_mac));
    crypto::secure_zero(expected_mac, sizeof(expected_mac));
    if (!mac_ok) {
        crypto::secure_zero(kek, sizeof(kek));
        crypto::secure_zero(&kb, sizeof(kb));
        return false;
    }

    crypto::ChaCha20 chacha{};
    chacha.init(kek, 1, kb.nonce);
    chacha.crypt(kb.wrapped_fmek, sizeof(kb.wrapped_fmek));
    chacha.wipe();
    crypto::secure_zero(kek, sizeof(kek));

    for (size_t i = 0; i < 32; ++i) g_fmek[i] = kb.wrapped_fmek[i];
    crypto::secure_zero(&kb, sizeof(kb));

    g_fmek_present = true;
    g_mode = Mode::AFU;
    g_screen_locked = false;
    g_has_keybag = true;
    ++g_unlock_count;

    services::log_event("securityd", services::EventSeverity::Info,
                        "First Unlock succeeded -> AFU mode active (FS keys in RAM)");
    return true;
}

bool rekey_password(fs::Volume* vol, const char* old_password, const char* new_password) {
    if (!vol || !vol->mounted || !old_password || !new_password || new_password[0] == '\0') return false;
    if (!is_afu()) {
        if (!unlock_first(vol, old_password)) return false;
    }
    return seal_fmek_to_disk(vol, new_password, g_fmek);
}

void set_screen_locked(bool locked) {
    g_screen_locked = locked;
}

bool copy_fmek_if_afu(uint8_t out_key[32]) {
    if (!out_key || g_mode != Mode::AFU || !g_fmek_present) return false;
    for (size_t i = 0; i < 32; ++i) out_key[i] = g_fmek[i];
    return true;
}

uint32_t encrypt_user_tree(fs::Volume* vol) {
    if (!vol || !vol->mounted || !is_afu()) return 0;

    static uint8_t s_plain_buf[65536]{};
    uint32_t count = 0;

    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        const fs::FileRecord& rec = vol->records[i];
        if (!rec.in_use || rec.type == fs::EntryType::Directory || rec.encrypted || rec.system_sealed) {
            continue;
        }
        char path[fs::kMaxPathLen]{};
        if (!build_full_path(vol, &rec, path, sizeof(path))) continue;
        if (!starts_with(path, "/Users/") && !starts_with(path, "/ProgramData/")) {
            continue;
        }
        if (rec.size_bytes > sizeof(s_plain_buf)) continue;

        const size_t sz = static_cast<size_t>(rec.size_bytes);
        size_t rd = 0;
        if (sz > 0) {
            if (fs::read_file_bytes(vol, path, 0, sz, s_plain_buf, &rd) != fs::Status::Ok || rd != sz) {
                continue;
            }
        }
        if (fs::set_encrypted(vol, path, true) != fs::Status::Ok) {
            continue;
        }
        if (sz > 0) {
            fs::FileHandle* wh = nullptr;
            if (fs::open(vol, path, fs::OpenFlags::Write | fs::OpenFlags::Truncate, &wh) == fs::Status::Ok) {
                size_t wr = 0;
                (void)fs::write(vol, wh, sz, s_plain_buf, &wr);
                (void)fs::close(vol, wh);
            }
        }
        ++count;
    }

    crypto::secure_zero(s_plain_buf, sizeof(s_plain_buf));
    if (count > 0) (void)fs::sync(vol);
    return count;
}

void show_status(fs::Volume* vol) {
    uint32_t enc_cnt = 0;
    uint32_t plain_cnt = 0;
    if (vol && vol->mounted) {
        for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
            if (!vol->records[i].in_use || vol->records[i].type == fs::EntryType::Directory) continue;
            if (vol->records[i].encrypted) ++enc_cnt;
            else ++plain_cnt;
        }
    }

    console_write_line("============================================================");
    console_write("TristOS Security Vault Mode: ");
    console_write_line(is_afu()
                           ? "AFU (After First Unlock - FS keys active in RAM)"
                           : "BFU (Before First Unlock - FS keys PURGED from RAM)");
    console_write("  FMEK Key in RAM: ");
    console_write_line(g_fmek_present ? "PRESENT (256-bit ChaCha20 active)" : "PURGED (zeroed out)");
    console_write("  Screen Lock:     ");
    console_write_line(g_screen_locked ? "Locked" : "Unlocked");
    console_write("  Keybag (/TristOS/Config/keybag.dat): ");
    console_write_line(g_has_keybag ? "Sealed (PBKDF2-HMAC-SHA256 x4096 + HMAC)" : "Not provisioned");
    console_write("  Encrypted Files: ");
    console_write_dec(enc_cnt);
    console_write("   System/Plain Files: ");
    console_write_dec(plain_cnt);
    console_write_line("");
    console_write("  Unlocks / Purges since boot: ");
    console_write_dec(g_unlock_count);
    console_write(" / ");
    console_write_dec(g_purge_count);
    console_write_line("");
    console_write_line("============================================================");
}

} // namespace trist::security
