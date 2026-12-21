// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "store_ota.hpp"
#include "api.hpp"
#include "codecs.hpp"
#include "drivers/power.hpp"
#include "fs.hpp"
#include "installer.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "partitions.hpp"
#include "pmm.hpp"
#include "services.hpp"
#include "storage.hpp"
#include "texe.hpp"
#include "uefi_esp.hpp"
#include "users.hpp"
#include "version.hpp"
#include "web.hpp"

namespace trist::store_ota {
namespace {

inline constexpr size_t kMaxHttpRxBytes = 409600; // Fits 384 KiB KERNEL.BIN + HTTP headers

StoreConfig g_store_cfg{
    "http://10.0.2.2:8080/store/catalog.idx",
    "stable",
    false
};

char g_ota_url[kMaxUrlLen] = "http://10.0.2.2:8080/ota/latest.ini";
char g_ota_channel[24] = "stable";

StoreItem g_items[kMaxStoreItems]{};
size_t g_item_count = 0;
OtaManifest g_ota{};
bool g_initialized = false;

char low(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
}

bool cstr_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (low(a[i]) != low(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

bool begins_with(const char* s, const char* pfx) {
    if (!s || !pfx) return false;
    while (*pfx != '\0' && *s == *pfx) { ++s; ++pfx; }
    return *pfx == '\0';
}

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

size_t cstr_len(const char* s) {
    size_t n = 0;
    if (s) while (s[n] != '\0') ++n;
    return n;
}

uint32_t parse_u32(const char* s) {
    uint32_t v = 0;
    for (size_t i = 0; s && s[i] >= '0' && s[i] <= '9'; ++i) {
        v = v * 10u + static_cast<uint32_t>(s[i] - '0');
    }
    return v;
}

void sha256_hex(const uint8_t* data, size_t len, char out_hex[65]) {
    static constexpr char kHex[] = "0123456789abcdef";
    uint8_t digest[32]{};
    trist_sha256(data, len, digest);
    for (size_t i = 0; i < 32; ++i) {
        out_hex[i * 2 + 0] = kHex[(digest[i] >> 4) & 0xFu];
        out_hex[i * 2 + 1] = kHex[digest[i] & 0xFu];
    }
    out_hex[64] = '\0';
}

void ensure_config_dir(fs::Volume* vol) {
    if (!vol || !vol->mounted) return;
    const fs::FileRecord* tr = fs::find(vol, "TristOS");
    if (!tr) return;
    if (!fs::find_child(vol, tr->inode, "Config")) {
        (void)fs::create_directory(vol, tr->inode, "Config", 0, users::kGroupAdmins);
    }
    if (!fs::find_child(vol, tr->inode, "Temp")) {
        (void)fs::create_directory(vol, tr->inode, "Temp", 0, users::kGroupAdmins);
    }
}

bool write_text_file(const char* path, const char* content) {
    auto* vol = active_volume();
    if (!vol || !vol->mounted || !path || !content) return false;
    ensure_config_dir(vol);
    fs::FileHandle* fh = nullptr;
    if (fs::open(vol, path, fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &fh) != fs::Status::Ok) {
        return false;
    }
    size_t wr = 0;
    const fs::Status st = fs::write(vol, fh, cstr_len(content), content, &wr);
    (void)fs::close(vol, fh);
    (void)fs::sync(vol);
    return st == fs::Status::Ok;
}

void save_configs() {
    char buf[512]{};
    size_t p = 0;
    auto push = [&](const char* s) {
        for (size_t i = 0; s && s[i] != '\0' && p + 1 < sizeof(buf); ++i) buf[p++] = s[i];
    };
    push("STORE_URL="); push(g_store_cfg.server_url);
    push("\nOTA_URL="); push(g_ota_url);
    push("\nOTA_CHANNEL="); push(g_ota_channel);
    push("\nALLOW_UNSIGNED="); push(g_store_cfg.allow_unsigned ? "1\n" : "0\n");
    (void)write_text_file("/TristOS/Config/store_ota.cfg", buf);
}

void load_configs() {
    auto* vol = active_volume();
    if (!vol || !vol->mounted) return;
    char buf[512]{};
    size_t rd = 0;
    if (fs::read_file_bytes(vol, "/TristOS/Config/store_ota.cfg", 0, sizeof(buf) - 1, buf, &rd) != fs::Status::Ok || rd == 0) {
        return;
    }
    buf[rd] = '\0';
    size_t i = 0;
    while (i < rd) {
        const size_t s = i;
        while (i < rd && buf[i] != '\n' && buf[i] != '\r') ++i;
        buf[i] = '\0';
        const char* line = &buf[s];
        if (begins_with(line, "STORE_URL=")) cstr_copy(g_store_cfg.server_url, sizeof(g_store_cfg.server_url), line + 10);
        else if (begins_with(line, "OTA_URL=")) cstr_copy(g_ota_url, sizeof(g_ota_url), line + 8);
        else if (begins_with(line, "OTA_CHANNEL=")) cstr_copy(g_ota_channel, sizeof(g_ota_channel), line + 12);
        else if (begins_with(line, "ALLOW_UNSIGNED=1")) g_store_cfg.allow_unsigned = true;
        ++i;
    }
}

void seed_builtin_catalog() {
    g_item_count = 0;
    auto add = [&](ItemKind kind, const char* id, const char* title, const char* ver, const char* pkg, const char* desc) {
        if (g_item_count >= kMaxStoreItems) return;
        StoreItem& it = g_items[g_item_count++];
        it = StoreItem{};
        it.in_use = true;
        it.builtin_fallback = true;
        it.kind = kind;
        cstr_copy(it.id, sizeof(it.id), id);
        cstr_copy(it.title, sizeof(it.title), title);
        cstr_copy(it.version, sizeof(it.version), ver);
        cstr_copy(it.pkg_path, sizeof(it.pkg_path), pkg);
        cstr_copy(it.description, sizeof(it.description), desc);

        auto* vol = active_volume();
        if (vol && vol->mounted) {
            char fpath[64] = "/Programs/";
            size_t p = 10;
            for (size_t k = 0; id[k] != '\0' && p + 6 < sizeof(fpath); ++k) fpath[p++] = id[k];
            const char* ext = ".texe";
            for (size_t k = 0; ext[k] != '\0' && p + 1 < sizeof(fpath); ++k) fpath[p++] = ext[k];
            fpath[p] = '\0';
            it.installed = (fs::find_path(vol, fpath) != nullptr);
        }
    };

    add(ItemKind::Game, "games",    "Trist Arcade (Snake & Guess)", "4.1.5", "/store/pkgs/games.texe",    "Classic Snake, Guess & Reaction arcade");
    add(ItemKind::App,  "paint",    "Trist Paint Studio",           "4.1.5", "/store/pkgs/paint.texe",    "ASCII & pixel canvas drawing studio");
    add(ItemKind::App,  "music",    "Trist Music & HDA Studio",     "4.1.5", "/store/pkgs/music.texe",    "Chiptune tone sequencer & audio mixer");
    add(ItemKind::App,  "hashutil", "Crypto & Hash Suite",          "4.1.5", "/store/pkgs/hashutil.texe", "SHA-256, HMAC, Base64 & CRC32 tool");
    add(ItemKind::App,  "hexedit",  "Hex & Sector Inspector",       "4.1.5", "/store/pkgs/hexedit.texe",  "Inspect T: files & raw LBA sectors");
    add(ItemKind::App,  "nettools", "Network & Safety Suite",       "4.1.5", "/store/pkgs/nettools.texe", "Wi-Fi 5, ARP, DHCP & anti-DDoS tools");
    add(ItemKind::Game, "spaceinv", "Starfall Shooter (ServerPkg)", "1.0", "/store/pkgs/spaceinv.texe", "Sample server-hosted arcade game pkg");
    add(ItemKind::App,  "notespro", "Notes Pro (ServerPkg)",        "1.0", "/store/pkgs/notespro.texe", "Sample server-hosted markdown notebook");
}

bool http_fetch_url(const char* url_str,
                    const uint8_t** out_body,
                    size_t* out_body_len,
                    uint8_t** out_alloc_buf,
                    uint32_t timeout_ms = 2500) {
    if (out_body) *out_body = nullptr;
    if (out_body_len) *out_body_len = 0;
    if (out_alloc_buf) *out_alloc_buf = nullptr;

    web::UrlInfo ui{};
    if (!web::parse_url(url_str, &ui)) return false;

    net::Ipv4Address ip{};
    if (!net::resolve_dns_a(ui.host, &ip, 1500)) {
        return false;
    }

    auto* rx = static_cast<uint8_t*>(pmm::kmalloc(kMaxHttpRxBytes));
    if (!rx) return false;

    size_t raw_len = 0;
    const bool ok = net::http_get(ip, ui.port, ui.host, ui.path,
                                  reinterpret_cast<char*>(rx), kMaxHttpRxBytes - 1, &raw_len, timeout_ms);
    if (!ok || raw_len < 12) {
        pmm::kfree(rx);
        return false;
    }

    // Verify HTTP status 200 / 2xx and split headers at "\r\n\r\n"
    size_t body_off = 0;
    for (size_t i = 0; i + 3 < raw_len; ++i) {
        if (rx[i] == '\r' && rx[i + 1] == '\n' && rx[i + 2] == '\r' && rx[i + 3] == '\n') {
            body_off = i + 4;
            break;
        }
    }
    if (body_off == 0) {
        // Check status "HTTP/1." even if raw text
        pmm::kfree(rx);
        return false;
    }

    // Ensure status line starts with HTTP/1.x 200 (or 2xx)
    bool status_2xx = false;
    for (size_t i = 0; i + 4 < body_off; ++i) {
        if (rx[i] == ' ') {
            status_2xx = (rx[i + 1] == '2');
            break;
        }
    }
    if (!status_2xx) {
        pmm::kfree(rx);
        return false;
    }

    *out_alloc_buf = rx;
    if (out_body) *out_body = rx + body_off;
    if (out_body_len) *out_body_len = raw_len - body_off;
    return true;
}

void build_sibling_url(const char* base_url, const char* rel_or_abs, char* out, size_t cap) {
    if (begins_with(rel_or_abs, "http://") || begins_with(rel_or_abs, "https://")) {
        cstr_copy(out, cap, rel_or_abs);
        return;
    }
    // Extract scheme://host[:port] from base_url
    size_t pos = 0;
    size_t slashes = 0;
    while (base_url[pos] != '\0') {
        if (base_url[pos] == '/') {
            ++slashes;
            if (slashes == 3) break;
        }
        ++pos;
    }
    size_t dst = 0;
    for (size_t i = 0; i < pos && dst + 1 < cap; ++i) out[dst++] = base_url[i];
    if (rel_or_abs && rel_or_abs[0] != '/' && dst + 1 < cap) out[dst++] = '/';
    for (size_t i = 0; rel_or_abs && rel_or_abs[i] != '\0' && dst + 1 < cap; ++i) {
        out[dst++] = rel_or_abs[i];
    }
    out[dst] = '\0';
}

void parse_catalog_line(char* line) {
    if (!begins_with(line, "ITEM|")) return;
    StoreItem item{};
    item.in_use = true;

    size_t i = 5;
    while (line[i] != '\0') {
        size_t fstart = i;
        while (line[i] != '\0' && line[i] != '|') ++i;
        if (line[i] == '|') line[i++] = '\0';
        const char* tok = &line[fstart];

        if (begins_with(tok, "id=")) cstr_copy(item.id, sizeof(item.id), tok + 3);
        else if (begins_with(tok, "type=game")) item.kind = ItemKind::Game;
        else if (begins_with(tok, "type=app")) item.kind = ItemKind::App;
        else if (begins_with(tok, "ver=")) cstr_copy(item.version, sizeof(item.version), tok + 4);
        else if (begins_with(tok, "size=")) item.size_bytes = parse_u32(tok + 5);
        else if (begins_with(tok, "sha256=")) cstr_copy(item.sha256, sizeof(item.sha256), tok + 7);
        else if (begins_with(tok, "url=")) cstr_copy(item.pkg_path, sizeof(item.pkg_path), tok + 4);
        else if (begins_with(tok, "title=")) cstr_copy(item.title, sizeof(item.title), tok + 6);
        else if (begins_with(tok, "desc=")) cstr_copy(item.description, sizeof(item.description), tok + 5);
    }

    if (item.id[0] == '\0' || item.pkg_path[0] == '\0') return;
    if (item.title[0] == '\0') cstr_copy(item.title, sizeof(item.title), item.id);

    // Check if installed on T:
    auto* vol = active_volume();
    if (vol && vol->mounted) {
        char fpath[64] = "/Programs/";
        size_t p = 10;
        for (size_t k = 0; item.id[k] != '\0' && p + 6 < sizeof(fpath); ++k) fpath[p++] = item.id[k];
        const char* ext = ".texe";
        for (size_t k = 0; ext[k] != '\0' && p + 1 < sizeof(fpath); ++k) fpath[p++] = ext[k];
        fpath[p] = '\0';
        item.installed = (fs::find_path(vol, fpath) != nullptr);
    }

    // Update existing entry if matching id, else append
    for (size_t s = 0; s < g_item_count; ++s) {
        if (cstr_eq_ci(g_items[s].id, item.id)) {
            g_items[s] = item;
            return;
        }
    }
    if (g_item_count < kMaxStoreItems) {
        g_items[g_item_count++] = item;
    }
}

bool version_is_newer(uint16_t maj, uint16_t min, uint16_t pat) {
    if (maj != version::kMajor) return maj > version::kMajor;
    if (min != version::kMinor) return min > version::kMinor;
    return pat > version::kPatch;
}

} // namespace

void init() {
    if (g_initialized) return;
    g_initialized = true;
    load_configs();
    seed_builtin_catalog();
}

const StoreConfig& store_config() { init(); return g_store_cfg; }
const char* ota_server_url() { init(); return g_ota_url; }
const char* ota_channel() { init(); return g_ota_channel; }
const OtaManifest& ota_status() { init(); return g_ota; }

void set_store_server_url(const char* url) {
    init();
    if (!url || url[0] == '\0') return;
    cstr_copy(g_store_cfg.server_url, sizeof(g_store_cfg.server_url), url);
    save_configs();
    services::log_event("store", services::EventSeverity::Info, "Updated Trist Store server URL");
}

void set_ota_server_url(const char* url) {
    init();
    if (!url || url[0] == '\0') return;
    cstr_copy(g_ota_url, sizeof(g_ota_url), url);
    save_configs();
    services::log_event("updated", services::EventSeverity::Info, "Updated OTA update server URL");
}

void set_ota_channel(const char* channel) {
    init();
    if (!channel || channel[0] == '\0') return;
    cstr_copy(g_ota_channel, sizeof(g_ota_channel), channel);
    save_configs();
}

bool sync_store_catalog() {
    init();
    seed_builtin_catalog();

    const uint8_t* body = nullptr;
    size_t body_len = 0;
    uint8_t* alloc = nullptr;
    if (!http_fetch_url(g_store_cfg.server_url, &body, &body_len, &alloc, 2500)) {
        services::log_event("store", services::EventSeverity::Warning, "Store server unreachable; showing local catalog");
        return false;
    }

    char* text = reinterpret_cast<char*>(alloc);
    // Ensure NUL-safe line scanning over body slice
    size_t off = static_cast<size_t>(body - alloc);
    size_t end = off + body_len;
    if (end >= kMaxHttpRxBytes) end = kMaxHttpRxBytes - 1;
    text[end] = '\0';

    while (off < end) {
        const size_t ls = off;
        while (off < end && text[off] != '\n' && text[off] != '\r') ++off;
        text[off] = '\0';
        parse_catalog_line(&text[ls]);
        ++off;
    }

    pmm::kfree(alloc);
    services::log_event("store", services::EventSeverity::Info, "Synced Trist Store catalog from server");
    services::push_notification("Trist Store", "Catalog updated from server");
    return true;
}

size_t store_item_count() { init(); return g_item_count; }
const StoreItem* store_item(size_t index) { init(); return (index < g_item_count) ? &g_items[index] : nullptr; }

bool install_store_item(const char* id) {
    init();
    if (!id || id[0] == '\0') return false;
    StoreItem* target = nullptr;
    for (size_t i = 0; i < g_item_count; ++i) {
        if (cstr_eq_ci(g_items[i].id, id)) { target = &g_items[i]; break; }
    }
    if (!target) {
        console_write_line("Trist Store: package ID not found. Run 'STORE sync' first.");
        return false;
    }

    auto* vol = active_volume();
    if (!vol || !vol->mounted) {
        console_write_line("Trist Store: volume T: not mounted.");
        return false;
    }

    // Consult the OS Signed-In User Age API before downloading Store packages
    api::UserAgeInfo age_info{};
    const api::Status age_st = api::get_user_age_info(age_info);
    if (age_st == api::Status::AgeRequired) {
        console_write_line("AGE COMPLIANCE BLOCK: California/UK user must set age in Settings -> Compliance.");
        services::log_event("store", services::EventSeverity::Security, "Blocked install: required regional age unset");
        return false;
    }
    if (age_st == api::Status::Ok && age_info.coppa_restricted != 0) {
        console_write("COPPA / Minor Age Signal: account=");
        console_write(age_info.username);
        console_write_line(" is Under-13; telemetry disabled and minor safeguards active.");
    }

    char pkg_url[kMaxUrlLen]{};
    build_sibling_url(g_store_cfg.server_url, target->pkg_path, pkg_url, sizeof(pkg_url));
    console_write("Downloading "); console_write(target->title); console_write(" from "); console_write_line(pkg_url);

    const uint8_t* body = nullptr;
    size_t body_len = 0;
    uint8_t* alloc = nullptr;
    if (!http_fetch_url(pkg_url, &body, &body_len, &alloc, 4000) || body_len == 0) {
        console_write_line("Download failed or server unreachable.");
        return false;
    }

    // Verify SHA-256 checksum when provided by catalog
    if (target->sha256[0] != '\0') {
        char got_hex[65]{};
        sha256_hex(body, body_len, got_hex);
        if (!cstr_eq_ci(got_hex, target->sha256) && !g_store_cfg.allow_unsigned) {
            console_write_line("SECURITY ERROR: Package SHA-256 mismatch! Install aborted.");
            services::log_event("store", services::EventSeverity::Security, "Rejected package with SHA-256 mismatch");
            pmm::kfree(alloc);
            return false;
        }
    } else if (!g_store_cfg.allow_unsigned) {
        console_write_line("SECURITY WARNING: Package missing SHA-256 digest (enable ALLOW_UNSIGNED or add sha256= to server catalog).");
        pmm::kfree(alloc);
        return false;
    }

    char dst_path[64] = "/Programs/";
    size_t p = 10;
    for (size_t k = 0; target->id[k] != '\0' && p + 6 < sizeof(dst_path); ++k) dst_path[p++] = target->id[k];
    const char* ext = ".texe";
    for (size_t k = 0; ext[k] != '\0' && p + 1 < sizeof(dst_path); ++k) dst_path[p++] = ext[k];
    dst_path[p] = '\0';

    fs::FileHandle* fh = nullptr;
    if (fs::open(vol, dst_path, fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &fh) != fs::Status::Ok) {
        pmm::kfree(alloc);
        console_write_line("Failed writing package to T:\\Programs.");
        return false;
    }
    size_t wr = 0;
    const fs::Status wst = fs::write(vol, fh, body_len, body, &wr);
    (void)fs::close(vol, fh);
    (void)fs::sync(vol);
    pmm::kfree(alloc);

    if (wst != fs::Status::Ok || wr != body_len) {
        console_write_line("Disk write error while saving package.");
        return false;
    }

    target->installed = true;
    services::log_event("store", services::EventSeverity::Info, target->title);
    services::push_notification("Installed from Trist Store", target->title);
    console_write("Installed "); console_write(target->title);
    console_write(" -> T:"); console_write_line(dst_path);
    return true;
}

bool remove_store_item(const char* id) {
    init();
    if (!id || id[0] == '\0') return false;
    auto* vol = active_volume();
    if (!vol || !vol->mounted) return false;

    char dst_path[64] = "/Programs/";
    size_t p = 10;
    for (size_t k = 0; id[k] != '\0' && p + 6 < sizeof(dst_path); ++k) dst_path[p++] = id[k];
    const char* ext = ".texe";
    for (size_t k = 0; ext[k] != '\0' && p + 1 < sizeof(dst_path); ++k) dst_path[p++] = ext[k];
    dst_path[p] = '\0';

    if (fs::remove(vol, dst_path) != fs::Status::Ok) return false;
    (void)fs::sync(vol);
    for (size_t i = 0; i < g_item_count; ++i) {
        if (cstr_eq_ci(g_items[i].id, id)) g_items[i].installed = false;
    }
    return true;
}

bool check_ota_updates() {
    init();
    g_ota = OtaManifest{};

    const uint8_t* body = nullptr;
    size_t body_len = 0;
    uint8_t* alloc = nullptr;
    if (!http_fetch_url(g_ota_url, &body, &body_len, &alloc, 2500)) {
        services::log_event("updated", services::EventSeverity::Warning, "OTA server unreachable");
        return false;
    }

    char* text = reinterpret_cast<char*>(alloc);
    size_t off = static_cast<size_t>(body - alloc);
    size_t end = off + body_len;
    if (end >= kMaxHttpRxBytes) end = kMaxHttpRxBytes - 1;
    text[end] = '\0';

    while (off < end) {
        const size_t ls = off;
        while (off < end && text[off] != '\n' && text[off] != '\r') ++off;
        text[off] = '\0';
        const char* line = &text[ls];
        if (begins_with(line, "VERSION=")) cstr_copy(g_ota.version, sizeof(g_ota.version), line + 8);
        else if (begins_with(line, "MAJOR=")) g_ota.major = static_cast<uint16_t>(parse_u32(line + 6));
        else if (begins_with(line, "MINOR=")) g_ota.minor = static_cast<uint16_t>(parse_u32(line + 6));
        else if (begins_with(line, "PATCH=")) g_ota.patch = static_cast<uint16_t>(parse_u32(line + 6));
        else if (begins_with(line, "CHANNEL=")) cstr_copy(g_ota.channel, sizeof(g_ota.channel), line + 8);
        else if (begins_with(line, "KERNEL_URL=")) cstr_copy(g_ota.kernel_url, sizeof(g_ota.kernel_url), line + 11);
        else if (begins_with(line, "KERNEL_SHA256=")) cstr_copy(g_ota.kernel_sha256, sizeof(g_ota.kernel_sha256), line + 14);
        else if (begins_with(line, "KERNEL_SIZE=")) g_ota.kernel_size = parse_u32(line + 12);
        else if (begins_with(line, "EFI_URL=")) cstr_copy(g_ota.efi_url, sizeof(g_ota.efi_url), line + 8);
        else if (begins_with(line, "EFI_SHA256=")) cstr_copy(g_ota.efi_sha256, sizeof(g_ota.efi_sha256), line + 11);
        else if (begins_with(line, "EFI_SIZE=")) g_ota.efi_size = parse_u32(line + 9);
        else if (begins_with(line, "NOTES=")) cstr_copy(g_ota.notes, sizeof(g_ota.notes), line + 6);
        ++off;
    }
    pmm::kfree(alloc);

    g_ota.fetched = (g_ota.version[0] != '\0');
    g_ota.update_available = g_ota.fetched && version_is_newer(g_ota.major, g_ota.minor, g_ota.patch);
    if (g_ota.update_available) {
        services::push_notification("TristOS OTA Available", g_ota.version);
        services::log_event("updated", services::EventSeverity::Info, g_ota.version);
    }
    return g_ota.fetched;
}

bool download_and_stage_ota() {
    init();
    if (!g_ota.fetched && !check_ota_updates()) {
        console_write_line("OTA: Could not fetch manifest from update server.");
        return false;
    }
    if (!g_ota.update_available) {
        console_write("OTA: System is already up to date (");
        console_write(version::kVersion); console_write_line(").");
        return false;
    }
    if (g_ota.kernel_url[0] == '\0' || g_ota.kernel_sha256[0] == '\0') {
        console_write_line("OTA SECURITY ERROR: Manifest missing KERNEL_URL or KERNEL_SHA256.");
        return false;
    }

    auto* vol = active_volume();
    if (!vol || !vol->mounted) return false;
    ensure_config_dir(vol);

    auto fetch_and_stage = [&](const char* rel_url, const char* expected_sha, uint32_t expected_sz, const char* stage_path) -> bool {
        char full[kMaxUrlLen]{};
        build_sibling_url(g_ota_url, rel_url, full, sizeof(full));
        console_write("OTA: Downloading "); console_write_line(full);

        const uint8_t* body = nullptr;
        size_t len = 0;
        uint8_t* alloc = nullptr;
        if (!http_fetch_url(full, &body, &len, &alloc, 6000) || len == 0) {
            console_write_line("OTA: Download failed.");
            return false;
        }
        if (expected_sz > 0 && len != expected_sz) {
            console_write_line("OTA ERROR: Payload byte length mismatch.");
            pmm::kfree(alloc);
            return false;
        }
        char got_hex[65]{};
        sha256_hex(body, len, got_hex);
        if (!cstr_eq_ci(got_hex, expected_sha)) {
            console_write_line("OTA SECURITY ERROR: SHA-256 verification failed!");
            services::log_event("updated", services::EventSeverity::Security, "Rejected OTA payload (SHA-256 mismatch)");
            pmm::kfree(alloc);
            return false;
        }

        fs::FileHandle* fh = nullptr;
        if (fs::open(vol, stage_path, fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &fh) != fs::Status::Ok) {
            pmm::kfree(alloc);
            return false;
        }
        size_t wr = 0;
        const fs::Status st = fs::write(vol, fh, len, body, &wr);
        (void)fs::close(vol, fh);
        pmm::kfree(alloc);
        return (st == fs::Status::Ok && wr == len);
    };

    if (!fetch_and_stage(g_ota.kernel_url, g_ota.kernel_sha256, g_ota.kernel_size, "/TristOS/Temp/ota_kernel.bin")) {
        return false;
    }
    if (g_ota.efi_url[0] != '\0' && g_ota.efi_sha256[0] != '\0') {
        if (!fetch_and_stage(g_ota.efi_url, g_ota.efi_sha256, g_ota.efi_size, "/TristOS/Temp/ota_bootx64.efi")) {
            return false;
        }
    }

    (void)write_text_file("/TristOS/Config/ota_staged.cfg", g_ota.version);
    g_ota.staged_ready = true;
    (void)fs::sync(vol);
    services::log_event("updated", services::EventSeverity::Info, "Staged verified OTA update on T:");
    services::push_notification("OTA Ready to Apply", g_ota.version);
    console_write("OTA: Verified and staged TristOS "); console_write_line(g_ota.version);
    return true;
}

bool apply_staged_ota_and_reboot(bool auto_reboot) {
    init();
    auto* vol = active_volume();
    if (!vol || !vol->mounted || !vol->device) {
        console_write_line("OTA: Target system drive not mounted.");
        return false;
    }
    const fs::FileRecord* krec = fs::find_path(vol, "/TristOS/Temp/ota_kernel.bin");
    if (!krec || krec->size_bytes == 0 || krec->size_bytes > 393216u) {
        console_write_line("OTA: No valid staged kernel found. Run 'OTA download' first.");
        return false;
    }

    auto* kbuf = static_cast<uint8_t*>(pmm::kmalloc(393216u));
    if (!kbuf) return false;
    size_t krd = 0;
    if (fs::read_file_bytes(vol, "/TristOS/Temp/ota_kernel.bin", 0, krec->size_bytes, kbuf, &krd) != fs::Status::Ok ||
        krd != krec->size_bytes) {
        pmm::kfree(kbuf);
        return false;
    }

    storage::BlockDevice* dev = vol->device;
    partitions::MbrSector mbr{};
    const bool has_mbr = (partitions::read_mbr(dev, &mbr) == partitions::Status::Ok);

    if (has_mbr && partitions::is_gpt_protective_mbr(mbr)) {
        // UEFI GPT install: update FAT32/FAT16 EFI System Partition (Partition 1)
        partitions::GptPartitionInfo gpt[4]{};
        size_t gcnt = 0;
        if (partitions::read_gpt_partitions(dev, gpt, 4, &gcnt) != partitions::Status::Ok || gcnt < 1) {
            pmm::kfree(kbuf);
            return false;
        }
        const fs::FileRecord* erec = fs::find_path(vol, "/TristOS/Temp/ota_bootx64.efi");
        uint8_t* ebuf = nullptr;
        size_t erd = 0;
        if (erec && erec->size_bytes > 0 && erec->size_bytes <= 262144u) {
            ebuf = static_cast<uint8_t*>(pmm::kmalloc(erec->size_bytes));
            if (ebuf) {
                (void)fs::read_file_bytes(vol, "/TristOS/Temp/ota_bootx64.efi", 0, erec->size_bytes, ebuf, &erd);
            }
        }
        if (ebuf && erd > 0) {
            const bool esp_ok = uefi_esp::format_and_populate(dev, gpt[0].first_lba, gpt[0].sector_count(),
                                                                ebuf, erd, kbuf, krd);
            pmm::kfree(ebuf);
            if (!esp_ok) { pmm::kfree(kbuf); return false; }
        } else {
            console_write_line("OTA: GPT ESP requires staged BOOTX64.EFI payload.");
            if (ebuf) pmm::kfree(ebuf);
            pmm::kfree(kbuf);
            return false;
        }
    } else if (vol->base_offset > 0) {
        // Legacy BIOS MBR install: write kernel binary at LBA 17..
        if (dev->write_bytes(17ULL * 512ULL, 393216u, kbuf) != storage::Status::Ok) {
            pmm::kfree(kbuf);
            return false;
        }
        (void)dev->flush();
    } else {
        console_write_line("OTA: Running in RAMDisk / LBA0 volume; staged files saved on T: only.");
    }

    pmm::kfree(kbuf);
    (void)fs::sync(vol);
    console_write_line("OTA: System image updated successfully!");
    services::log_event("updated", services::EventSeverity::Info, "Applied staged OTA OS update");

    if (auto_reboot) {
        console_write_line("Rebooting into updated TristOS...");
        drivers::power::reboot();
    }
    return true;
}

void updated_service_tick(uint64_t now_ms) {
    (void)now_ms;
    // Track staged OTA state cleanly without stalling cooperative UI loop
    static bool s_notified = false;
    if (!s_notified) {
        auto* vol = active_volume();
        if (vol && vol->mounted && fs::find_path(vol, "/TristOS/Config/ota_staged.cfg") != nullptr) {
            g_ota.staged_ready = true;
            services::push_notification("OTA Pending Reboot", "Run 'OTA apply' to install");
            s_notified = true;
        }
    }
}

void run_store_app() {
    init();
    for (;;) {
        console_write_line("");
        console_write_line("+---------------- store.texe (Trist Store 4.1.5) ----------------+");
        console_write("  Server: "); console_write_line(g_store_cfg.server_url);
        console_write("  Unsigned pkgs: "); console_write_line(g_store_cfg.allow_unsigned ? "ALLOWED" : "BLOCKED (SHA-256 required)");
        {
            api::UserAgeInfo age_info{};
            const api::Status ast = api::get_user_age_info(age_info);
            console_write("  Age API Signal: ");
            if (ast == api::Status::Ok || ast == api::Status::AgeRequired) {
                console_write(age_info.country);
                console_write("/");
                console_write(age_info.state_region);
                console_write(" | bracket=");
                console_write_line(users::age_bracket_name(age_info.age_bracket));
            } else {
                console_write_line("No signed-in user");
            }
        }
        console_write_line("  Catalog:");
        for (size_t i = 0; i < g_item_count; ++i) {
            const auto& it = g_items[i];
            console_write("    ");
            console_write(it.kind == ItemKind::Game ? "[GAME] " : "[APP]  ");
            console_write(it.id); console_write("  ("); console_write(it.version); console_write(") ");
            console_write(it.installed ? "[INSTALLED] " : "[available] ");
            console_write_line(it.title);
        }
        console_write_line("  Commands: sync | server <url> | install <id> | remove <id> | allow-unsigned | back");
        console_write("store> ");
        char line[192]{};
        console_read_line(line, sizeof(line));
        if (line[0] == '\0' || cstr_eq_ci(line, "back") || cstr_eq_ci(line, "exit") || cstr_eq_ci(line, "q")) return;

        if (cstr_eq_ci(line, "sync")) {
            (void)sync_store_catalog();
        } else if (begins_with(line, "server ")) {
            set_store_server_url(line + 7);
        } else if (begins_with(line, "install ")) {
            (void)install_store_item(line + 8);
        } else if (begins_with(line, "remove ")) {
            console_write_line(remove_store_item(line + 7) ? "Removed." : "Not found.");
        } else if (cstr_eq_ci(line, "allow-unsigned")) {
            g_store_cfg.allow_unsigned = !g_store_cfg.allow_unsigned;
            save_configs();
        } else {
            console_write_line("Unknown store command.");
        }
    }
}

void run_ota_app() {
    init();
    for (;;) {
        console_write_line("");
        console_write_line("+---------------- otaupdate.texe (Over-the-Air Updates) ----------------+");
        console_write("  Current OS:  "); console_write_line(version::kVersion);
        console_write("  OTA Server:  "); console_write_line(g_ota_url);
        console_write("  Channel:     "); console_write_line(g_ota_channel);
        if (g_ota.fetched) {
            console_write("  Latest Ver:  "); console_write(g_ota.version);
            console_write_line(g_ota.update_available ? "  [UPDATE AVAILABLE]" : "  [Up to date]");
            if (g_ota.notes[0] != '\0') {
                console_write("  Notes:       "); console_write_line(g_ota.notes);
            }
        }
        console_write("  Staged:      "); console_write_line(g_ota.staged_ready ? "YES (T:\\TristOS\\Temp\\ota_kernel.bin)" : "NO");
        console_write_line("  1-Check Updates  2-Download & Verify OTA  3-Apply & Reboot  4-Set URL  5-Channel  0-Exit");
        console_write("ota> ");
        char cmd[192]{};
        console_read_line(cmd, sizeof(cmd));
        if (cstr_eq_ci(cmd, "0") || cstr_eq_ci(cmd, "q") || cstr_eq_ci(cmd, "exit")) return;

        if (cstr_eq_ci(cmd, "1")) {
            console_write_line(check_ota_updates() ? "OTA manifest checked." : "OTA server unreachable.");
        } else if (cstr_eq_ci(cmd, "2")) {
            (void)download_and_stage_ota();
        } else if (cstr_eq_ci(cmd, "3")) {
            (void)apply_staged_ota_and_reboot(true);
        } else if (cstr_eq_ci(cmd, "4")) {
            console_write("New OTA URL (e.g. http://192.168.1.50:8080/ota/latest.ini): ");
            char u[kMaxUrlLen]{}; console_read_line(u, sizeof(u));
            set_ota_server_url(u);
        } else if (cstr_eq_ci(cmd, "5")) {
            console_write("Channel (stable/beta/nightly): ");
            char c[24]{}; console_read_line(c, sizeof(c));
            set_ota_channel(c);
        }
    }
}

} // namespace trist::store_ota
