// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "fs.hpp"
#include "c_runtime.h"
#include "crypto.hpp"
#include "partitions.hpp"
#include "security_vault.hpp"

namespace trist::fs {

namespace {

inline constexpr uint64_t kSuperblockOffset = 0;
inline constexpr uint64_t kDefaultDataStartOffset = sizeof(uint32_t) * 8 + sizeof(FileRecord) * kMaxFileRecords + 512;
inline constexpr uint64_t kJournalOffset = sizeof(uint32_t) * 8 + sizeof(FileRecord) * kMaxFileRecords;
inline constexpr uint32_t kJournalMagic = 0x54524A4Cu; // "TRJL"
inline constexpr const char* kAclDbPath = "/TristOS/Config/acls.db";

enum class JournalOp : uint32_t {
    None = 0,
    Write = 1,
    Create = 2,
    Rename = 3,
    Delete = 4,
    SetAttr = 5,
};

struct JournalSector {
    uint32_t magic;
    uint32_t version;
    uint64_t seq_id;
    uint32_t state; // 0 = Clean, 2 = Committed pending metadata sync
    uint32_t op;
    uint32_t target_inode;
    uint32_t reserved0;
    uint64_t size_bytes;
    uint64_t next_data_offset;
    uint8_t encrypted;
    uint8_t system_sealed;
    uint8_t reserved1[6];
    char name_snap[kMaxNameLen];
    uint32_t crc32;
    uint8_t padding[512 - 116];
} __attribute__((packed));
static_assert(sizeof(JournalSector) == 512, "JournalSector must fit cleanly in 512 bytes");

struct AclDbBlob {
    uint32_t magic;   // 0x5441434Cu "TACL"
    uint32_t version; // 1
    AclEntry entries[kMaxAclEntries];
};

uint64_t g_journal_seq = 0;
uint64_t g_journal_replays = 0;
uint32_t g_eff_uid = 0;
uint32_t g_eff_gid = 0;
AclEntry g_acls[kMaxAclEntries]{};
bool g_acls_loaded = false;

size_t cstr_len(const char* s) {
    if (!s) {
        return 0;
    }
    size_t len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    return len;
}

bool cstr_eq(const char* a, const char* b) {
    if (!a || !b) {
        return false;
    }
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

void cstr_copy_trunc(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0) {
        return;
    }
    size_t i = 0;
    if (src) {
        while (i + 1 < dst_cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

void mem_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

void mem_zero(void* dst, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        d[i] = 0;
    }
}

uint8_t compute_record_checksum(const FileRecord& rec) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&rec);
    uint8_t acc = 0x5A;
    for (size_t i = 0; i < offsetof(FileRecord, integrity_sig); ++i) {
        acc = static_cast<uint8_t>(((acc << 3) | (acc >> 5)) ^ bytes[i]);
    }
    return acc;
}

void stamp_record_signature(FileRecord& rec) {
    mem_zero(rec.integrity_sig, kSignatureSize);
    const uint8_t tag = compute_record_checksum(rec);
    for (size_t i = 0; i < kSignatureSize; ++i) {
        rec.integrity_sig[i] = static_cast<uint8_t>(tag ^ static_cast<uint8_t>(i * 17 + 0x3C));
    }
}

bool check_record_signature(const FileRecord& rec) {
    const uint8_t expected = compute_record_checksum(rec);
    for (size_t i = 0; i < kSignatureSize; ++i) {
        if (rec.integrity_sig[i] != static_cast<uint8_t>(expected ^ static_cast<uint8_t>(i * 17 + 0x3C))) {
            return false;
        }
    }
    return true;
}

FileRecord* find_record_mut(Volume* vol, uint32_t parent_inode, const char* name) {
    if (!vol || !name) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        FileRecord& r = vol->records[i];
        if (r.in_use && r.parent_inode == parent_inode && cstr_eq(r.name, name)) {
            return &r;
        }
    }
    return nullptr;
}

const FileRecord* find_record_const(const Volume* vol, uint32_t parent_inode, const char* name) {
    if (!vol || !name) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        const FileRecord& r = vol->records[i];
        if (r.in_use && r.parent_inode == parent_inode && cstr_eq(r.name, name)) {
            return &r;
        }
    }
    return nullptr;
}

const FileRecord* find_by_inode(const Volume* vol, uint32_t inode) {
    if (!vol || inode == kInvalidInode) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        const FileRecord& r = vol->records[i];
        if (r.in_use && r.inode == inode) {
            return &r;
        }
    }
    return nullptr;
}

FileRecord* find_by_inode_mut(Volume* vol, uint32_t inode) {
    if (!vol || inode == kInvalidInode) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        FileRecord& r = vol->records[i];
        if (r.in_use && r.inode == inode) {
            return &r;
        }
    }
    return nullptr;
}

FileRecord* allocate_record_slot(Volume* vol) {
    if (!vol) {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        if (!vol->records[i].in_use) {
            mem_zero(&vol->records[i], sizeof(FileRecord));
            vol->records[i].in_use = true;
            vol->records[i].inode = vol->next_inode++;
            ++vol->record_count;
            return &vol->records[i];
        }
    }
    return nullptr;
}

void reset_volume_tables(Volume* vol) {
    for (size_t i = 0; i < kMaxFileRecords; ++i) {
        mem_zero(&vol->records[i], sizeof(FileRecord));
    }
    for (size_t i = 0; i < kMaxOpenHandles; ++i) {
        mem_zero(&vol->handles[i], sizeof(FileHandle));
    }
    vol->magic = kVolumeMagic;
    vol->next_inode = kRootInode + 1;
    vol->next_data_offset = kDefaultDataStartOffset;
    vol->record_count = 0;
    vol->dirty = false;

    // Seed root directory record
    FileRecord& root = vol->records[0];
    root.inode = kRootInode;
    root.parent_inode = kInvalidInode;
    root.type = EntryType::Directory;
    root.version = 1;
    root.owner_uid = 0;
    root.group_gid = 0;
    root.size_bytes = 0;
    root.data_offset = 0;
    root.world_readable = true;
    root.system_sealed = false;
    root.encrypted = false;
    root.in_use = true;
    cstr_copy_trunc(root.name, kMaxNameLen, "/");
    stamp_record_signature(root);
    vol->record_count = 1;
}

struct ImageHeader {
    uint32_t magic;
    uint32_t next_inode;
    uint32_t record_count;
    uint32_t reserved;
    uint64_t next_data_offset;
};

void flush_journal_sector(Volume* vol, JournalOp op, const FileRecord* rec, uint32_t state) {
    if (!vol || !vol->device || vol->device->info().is_read_only()) return;
    if (vol->base_offset + kJournalOffset + sizeof(JournalSector) > vol->device->info().total_bytes()) return;

    JournalSector js{};
    js.magic = kJournalMagic;
    js.version = 1;
    js.seq_id = (state == 0) ? g_journal_seq : ++g_journal_seq;
    js.state = state;
    js.op = static_cast<uint32_t>(op);
    js.next_data_offset = vol->next_data_offset;
    if (rec != nullptr) {
        js.target_inode = rec->inode;
        js.size_bytes = rec->size_bytes;
        js.encrypted = rec->encrypted ? 1 : 0;
        js.system_sealed = rec->system_sealed ? 1 : 0;
        cstr_copy_trunc(js.name_snap, kMaxNameLen, rec->name);
    }
    js.crc32 = trist_c_crc32(&js, offsetof(JournalSector, crc32));
    (void)vol->device->write_bytes(vol->base_offset + kJournalOffset, sizeof(js), &js);
}

void replay_journal_if_pending(Volume* vol) {
    if (!vol || !vol->device) return;
    if (vol->base_offset + kJournalOffset + sizeof(JournalSector) > vol->device->info().total_bytes()) return;

    JournalSector js{};
    if (vol->device->read_bytes(vol->base_offset + kJournalOffset, sizeof(js), &js) != trist::storage::Status::Ok) {
        return;
    }
    if (js.magic != kJournalMagic || js.version != 1) return;
    const uint32_t calc = trist_c_crc32(&js, offsetof(JournalSector, crc32));
    if (calc != js.crc32) return;
    if (js.seq_id > g_journal_seq) g_journal_seq = js.seq_id;
    if (js.state != 2u) return; // Clean

    FileRecord* rec = find_by_inode_mut(vol, js.target_inode);
    if (rec != nullptr) {
        const JournalOp jop = static_cast<JournalOp>(js.op);
        if (jop == JournalOp::Delete) {
            rec->in_use = false;
            if (vol->record_count > 0) --vol->record_count;
        } else {
            rec->size_bytes = js.size_bytes;
            rec->encrypted = (js.encrypted != 0);
            rec->system_sealed = (js.system_sealed != 0);
            if (js.name_snap[0] != '\0') cstr_copy_trunc(rec->name, kMaxNameLen, js.name_snap);
            stamp_record_signature(*rec);
        }
        if (js.next_data_offset > vol->next_data_offset) {
            vol->next_data_offset = js.next_data_offset;
        }
        vol->dirty = true;
        ++g_journal_replays;
    }
}

Status persist_metadata(Volume* vol) {
    if (!vol) {
        return Status::InvalidArg;
    }
    if (!vol->device) {
        return Status::Ok;
    }
    if (vol->device->info().is_read_only()) {
        return Status::AccessDenied;
    }

    ImageHeader hdr{};
    hdr.magic = kVolumeMagic;
    hdr.next_inode = vol->next_inode;
    hdr.record_count = vol->record_count;
    hdr.reserved = 0;
    hdr.next_data_offset = vol->next_data_offset;

    trist::storage::Status st = vol->device->write_bytes(vol->base_offset + kSuperblockOffset, sizeof(hdr), &hdr);
    if (st != trist::storage::Status::Ok) {
        return Status::IoError;
    }

    const uint64_t table_offset = vol->base_offset + kSuperblockOffset + sizeof(ImageHeader);
    st = vol->device->write_bytes(table_offset, sizeof(FileRecord) * kMaxFileRecords, vol->records);
    if (st != trist::storage::Status::Ok) {
        return Status::IoError;
    }

    st = vol->device->flush();
    if (st != trist::storage::Status::Ok) {
        return Status::IoError;
    }

    flush_journal_sector(vol, JournalOp::None, nullptr, 0);
    vol->dirty = false;
    return Status::Ok;
}

Status load_metadata_at(Volume* vol, uint64_t base_offset) {
    if (!vol || !vol->device) {
        return Status::InvalidArg;
    }
    if (base_offset + kDefaultDataStartOffset > vol->device->info().total_bytes()) {
        return Status::NotFound;
    }

    ImageHeader hdr{};
    trist::storage::Status st = vol->device->read_bytes(base_offset + kSuperblockOffset, sizeof(hdr), &hdr);
    if (st != trist::storage::Status::Ok) {
        return Status::IoError;
    }
    if (hdr.magic != kVolumeMagic) {
        return Status::BadSignature;
    }

    const uint64_t table_offset = base_offset + kSuperblockOffset + sizeof(ImageHeader);
    st = vol->device->read_bytes(table_offset, sizeof(FileRecord) * kMaxFileRecords, vol->records);
    if (st != trist::storage::Status::Ok) {
        return Status::IoError;
    }

    for (size_t i = 0; i < kMaxOpenHandles; ++i) {
        mem_zero(&vol->handles[i], sizeof(FileHandle));
    }

    vol->base_offset = base_offset;
    vol->magic = hdr.magic;
    vol->next_inode = (hdr.next_inode > kRootInode) ? hdr.next_inode : (kRootInode + 1);
    vol->record_count = hdr.record_count;
    vol->next_data_offset = (hdr.next_data_offset >= kDefaultDataStartOffset)
                                ? hdr.next_data_offset
                                : kDefaultDataStartOffset;
    vol->dirty = false;
    replay_journal_if_pending(vol);
    if (vol->dirty) {
        (void)persist_metadata(vol);
    }
    return Status::Ok;
}

Status create_entry_internal(Volume* vol,
                           uint32_t parent_inode,
                           const char* name,
                           EntryType type,
                           uint16_t version,
                           bool world_readable,
                           bool system_sealed,
                           uint32_t owner_uid,
                           uint32_t group_gid) {
    if (!vol || !vol->mounted) {
        return Status::NotMounted;
    }
    if (!name || name[0] == '\0' || cstr_len(name) >= kMaxNameLen) {
        return Status::InvalidArg;
    }

    const FileRecord* parent = find_by_inode(vol, parent_inode);
    if (!parent) {
        return Status::NotFound;
    }
    if (parent->type != EntryType::Directory) {
        return Status::NotADirectory;
    }
    if (find_record_const(vol, parent_inode, name) != nullptr) {
        return Status::AlreadyExists;
    }

    FileRecord* rec = allocate_record_slot(vol);
    if (!rec) {
        return Status::TableFull;
    }

    rec->parent_inode = parent_inode;
    rec->type = type;
    rec->version = version;
    rec->owner_uid = owner_uid;
    rec->group_gid = group_gid;
    rec->size_bytes = 0;
    rec->data_offset = vol->next_data_offset;
    rec->world_readable = world_readable;
    rec->system_sealed = system_sealed;
    rec->encrypted = false;
    cstr_copy_trunc(rec->name, kMaxNameLen, name);
    stamp_record_signature(*rec);
    vol->dirty = true;
    flush_journal_sector(vol, JournalOp::Create, rec, 2);
    return Status::Ok;
}

bool starts_with_ci_path(const char* path, const char* prefix) {
    if (!path || !prefix) return false;
    for (size_t i = 0; prefix[i] != '\0'; ++i) {
        char a = path[i];
        char b = prefix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

void build_file_nonce(const FileRecord& rec, uint8_t nonce[12]) {
    const uint32_t ino = rec.inode;
    const uint32_t tag = 0x54524953u; // "TRIS"
    const uint32_t uid = rec.owner_uid ^ 0xA55A3C3Cu;
    nonce[0] = static_cast<uint8_t>(ino & 0xFFu);
    nonce[1] = static_cast<uint8_t>((ino >> 8) & 0xFFu);
    nonce[2] = static_cast<uint8_t>((ino >> 16) & 0xFFu);
    nonce[3] = static_cast<uint8_t>((ino >> 24) & 0xFFu);
    nonce[4] = static_cast<uint8_t>(tag & 0xFFu);
    nonce[5] = static_cast<uint8_t>((tag >> 8) & 0xFFu);
    nonce[6] = static_cast<uint8_t>((tag >> 16) & 0xFFu);
    nonce[7] = static_cast<uint8_t>((tag >> 24) & 0xFFu);
    nonce[8] = static_cast<uint8_t>(uid & 0xFFu);
    nonce[9] = static_cast<uint8_t>((uid >> 8) & 0xFFu);
    nonce[10] = static_cast<uint8_t>((uid >> 16) & 0xFFu);
    nonce[11] = static_cast<uint8_t>((uid >> 24) & 0xFFu);
}

void crypt_at_offset(const FileRecord& rec, const uint8_t key[32], uint64_t offset, uint8_t* data, size_t len) {
    if (!data || len == 0) return;
    uint8_t nonce[12]{};
    build_file_nonce(rec, nonce);

    uint32_t block_idx = static_cast<uint32_t>(offset / 64ULL);
    const size_t skip = static_cast<size_t>(offset % 64ULL);
    size_t done = 0;

    if (skip > 0) {
        uint8_t block_buf[64]{};
        const size_t first_take = (64u - skip < len) ? (64u - skip) : len;
        for (size_t i = 0; i < first_take; ++i) {
            block_buf[skip + i] = data[i];
        }
        crypto::ChaCha20 ch{};
        ch.init(key, block_idx, nonce);
        ch.crypt(block_buf, 64);
        ch.wipe();
        for (size_t i = 0; i < first_take; ++i) {
            data[i] = block_buf[skip + i];
        }
        crypto::secure_zero(block_buf, sizeof(block_buf));
        done += first_take;
        ++block_idx;
    }

    if (done < len) {
        crypto::ChaCha20 ch{};
        ch.init(key, block_idx, nonce);
        ch.crypt(data + done, len - done);
        ch.wipe();
    }
    crypto::secure_zero(nonce, sizeof(nonce));
}

} // namespace

Status bind_device(Volume* vol, trist::storage::BlockDevice* device) {
    if (!vol) {
        return Status::InvalidArg;
    }
    vol->device = device;
    return Status::Ok;
}

Status format(Volume* vol, trist::storage::BlockDevice* device, uint64_t base_offset) {
    if (!vol) {
        return Status::InvalidArg;
    }
    if (device != nullptr) {
        vol->device = device;
    }
    if (vol->device != nullptr && vol->device->info().is_read_only()) {
        return Status::AccessDenied;
    }

    vol->base_offset = base_offset;
    reset_volume_tables(vol);
    vol->mounted = true;
    vol->dirty = true;

    if (vol->device != nullptr) {
        return persist_metadata(vol);
    }
    return Status::Ok;
}

Status mount_at_offset(Volume* vol, trist::storage::BlockDevice* device, uint64_t base_offset) {
    if (!vol || !device) {
        return Status::InvalidArg;
    }
    if (vol->mounted) {
        return Status::AlreadyMounted;
    }
    vol->device = device;
    Status load_st = load_metadata_at(vol, base_offset);
    if (load_st != Status::Ok) {
        return load_st;
    }
    vol->mounted = true;
    return Status::Ok;
}

Status mount(Volume* vol, trist::storage::BlockDevice* device) {
    if (!vol) {
        return Status::InvalidArg;
    }
    if (vol->mounted) {
        return Status::AlreadyMounted;
    }
    if (device != nullptr) {
        vol->device = device;
    }

    if (vol->device != nullptr) {
        Status load_st = Status::NotFound;

        // 1. Probe MBR / GPT partition entries first
        trist::partitions::MbrSector mbr{};
        if (trist::partitions::read_mbr(vol->device, &mbr) == trist::partitions::Status::Ok) {
            if (trist::partitions::is_gpt_protective_mbr(mbr)) {
                trist::partitions::GptPartitionInfo gpt[16]{};
                size_t gcnt = 0;
                if (trist::partitions::read_gpt_partitions(vol->device, gpt, 16, &gcnt) == trist::partitions::Status::Ok) {
                    for (size_t i = 0; i < gcnt; ++i) {
                        load_st = load_metadata_at(vol, gpt[i].first_lba * 512ULL);
                        if (load_st == Status::Ok) break;
                    }
                }
            } else {
                for (size_t i = 0; i < trist::partitions::kMaxMbrPartitions; ++i) {
                    const auto& e = mbr.entries[i];
                    if (e.type != trist::partitions::kTypeEmpty && e.sector_count > 0) {
                        load_st = load_metadata_at(vol, static_cast<uint64_t>(e.start_lba) * 512ULL);
                        if (load_st == Status::Ok) break;
                    }
                }
            }
        }

        // 2. Fallback to legacy fixed offsets (LBA 512 and raw offset 0)
        if (load_st != Status::Ok) {
            load_st = load_metadata_at(vol, kInstalledPartitionOffset);
        }
        if (load_st != Status::Ok) {
            load_st = load_metadata_at(vol, 0);
        }
        if (load_st != Status::Ok) {
            return load_st;
        }
    } else if (vol->magic != kVolumeMagic) {
        vol->base_offset = 0;
        reset_volume_tables(vol);
    }

    vol->mounted = true;
    return Status::Ok;
}

Status sync(Volume* vol) {
    if (!vol) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }
    return persist_metadata(vol);
}

Status unmount(Volume* vol) {
    if (!vol) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }

    if (vol->dirty && vol->device != nullptr && !vol->device->info().is_read_only()) {
        Status st = persist_metadata(vol);
        if (st != Status::Ok) {
            return st;
        }
    }

    for (size_t i = 0; i < kMaxOpenHandles; ++i) {
        vol->handles[i].in_use = false;
    }
    vol->mounted = false;
    return Status::Ok;
}

Status create_directory(Volume* vol,
                        uint32_t parent_inode,
                        const char* name,
                        uint32_t owner_uid,
                        uint32_t group_gid) {
    return create_entry_internal(vol,
                                 parent_inode,
                                 name,
                                 EntryType::Directory,
                                 1,
                                 true,
                                 false,
                                 owner_uid,
                                 group_gid);
}

Status create(Volume* vol,
              const char* name,
              uint16_t version,
              bool world_readable) {
    return create_entry_internal(vol,
                                 kRootInode,
                                 name,
                                 EntryType::File,
                                 version,
                                 world_readable,
                                 false,
                                 0,
                                 0);
}

Status create_owned(Volume* vol,
                    uint32_t parent_inode,
                    const char* name,
                    uint16_t version,
                    bool world_readable,
                    bool system_sealed,
                    uint32_t owner_uid,
                    uint32_t group_gid) {
    return create_entry_internal(vol,
                                 parent_inode,
                                 name,
                                 EntryType::File,
                                 version,
                                 world_readable,
                                 system_sealed,
                                 owner_uid,
                                 group_gid);
}

Status create_app_data(Volume* vol,
                       uint32_t parent_inode,
                       const char* app_name,
                       uint16_t version,
                       uint32_t group_gid) {
    return create_entry_internal(vol,
                                 parent_inode,
                                 app_name,
                                 EntryType::AppData,
                                 version,
                                 false,
                                 false,
                                 0,
                                 group_gid);
}

const FileRecord* find(const Volume* vol, const char* name) {
    if (!vol || !vol->mounted || !name) {
        return nullptr;
    }
    return find_record_const(vol, kRootInode, name);
}

const FileRecord* find_child(const Volume* vol, uint32_t parent_inode, const char* name) {
    if (!vol || !vol->mounted || !name) {
        return nullptr;
    }
    return find_record_const(vol, parent_inode, name);
}

const FileRecord* find_path(const Volume* vol, const char* path) {
    if (!vol || !vol->mounted || !path || path[0] == '\0') {
        return nullptr;
    }
    if (cstr_eq(path, "/")) {
        return find_by_inode(vol, kRootInode);
    }

    uint32_t current_inode = kRootInode;
    const FileRecord* current = nullptr;
    size_t idx = 0;
    if (path[idx] == '/') {
        ++idx;
    }

    while (path[idx] != '\0') {
        char segment[kMaxNameLen];
        size_t seg_len = 0;
        while (path[idx] != '\0' && path[idx] != '/') {
            if (seg_len + 1 < kMaxNameLen) {
                segment[seg_len++] = path[idx];
            }
            ++idx;
        }
        segment[seg_len] = '\0';
        while (path[idx] == '/') {
            ++idx;
        }

        if (seg_len == 0) {
            continue;
        }

        current = find_record_const(vol, current_inode, segment);
        if (!current) {
            return nullptr;
        }
        current_inode = current->inode;
    }

    return current;
}

bool verify_signature(const Volume* vol, const FileRecord* record) {
    if (!vol || !record || !record->in_use) {
        return false;
    }
    return check_record_signature(*record);
}

Status rename_entry(Volume* vol, const char* path, const char* new_name) {
    if (!vol || !path || !new_name || new_name[0] == '\0' || cstr_len(new_name) >= kMaxNameLen) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) return Status::NotMounted;
    const FileRecord* found = find_path(vol, path);
    if (!found) return Status::NotFound;
    if (found->inode == kRootInode || found->system_sealed) return Status::AccessDenied;
    if (found->encrypted && !security::is_afu()) return Status::KeyLocked;
    if (find_record_const(vol, found->parent_inode, new_name) != nullptr) return Status::AlreadyExists;

    FileRecord* rec = find_by_inode_mut(vol, found->inode);
    if (!rec) return Status::NotFound;
    cstr_copy_trunc(rec->name, kMaxNameLen, new_name);
    stamp_record_signature(*rec);
    vol->dirty = true;
    flush_journal_sector(vol, JournalOp::Rename, rec, 2);
    return Status::Ok;
}

Status delete_entry(Volume* vol, const char* path) {
    if (!vol || !path) return Status::InvalidArg;
    if (!vol->mounted) return Status::NotMounted;
    const FileRecord* found = find_path(vol, path);
    if (!found) return Status::NotFound;
    if (found->inode == kRootInode || found->system_sealed) return Status::AccessDenied;
    if (found->encrypted && !security::is_afu()) return Status::KeyLocked;
    if (found->type == EntryType::Directory) {
        for (size_t i = 0; i < kMaxFileRecords; ++i) {
            if (vol->records[i].in_use && vol->records[i].parent_inode == found->inode) {
                return Status::AccessDenied;
            }
        }
    }
    FileRecord* rec = find_by_inode_mut(vol, found->inode);
    if (!rec) return Status::NotFound;
    rec->in_use = false;
    if (vol->record_count > 0) --vol->record_count;
    vol->dirty = true;
    flush_journal_sector(vol, JournalOp::Delete, rec, 2);
    return Status::Ok;
}

Status set_encrypted(Volume* vol, const char* path, bool encrypted) {
    if (!vol || !path) return Status::InvalidArg;
    if (!vol->mounted) return Status::NotMounted;
    const FileRecord* found = find_path(vol, path);
    if (!found) return Status::NotFound;
    FileRecord* rec = find_by_inode_mut(vol, found->inode);
    if (!rec) return Status::NotFound;
    rec->encrypted = encrypted;
    stamp_record_signature(*rec);
    vol->dirty = true;
    flush_journal_sector(vol, JournalOp::SetAttr, rec, 2);
    return Status::Ok;
}

void set_effective_identity(uint32_t uid, uint32_t gid) {
    g_eff_uid = uid;
    g_eff_gid = gid;
}

bool load_acls(Volume* vol) {
    if (!vol || !vol->mounted) return false;
    g_acls_loaded = true;
    mem_zero(g_acls, sizeof(g_acls));
    const FileRecord* rec = find_path(vol, kAclDbPath);
    if (!rec) return false;
    AclDbBlob blob{};
    size_t rd = 0;
    if (read_file_bytes(vol, kAclDbPath, 0, sizeof(blob), &blob, &rd) != Status::Ok || rd != sizeof(blob)) {
        return false;
    }
    if (blob.magic != 0x5441434Cu || blob.version != 1) return false;
    for (size_t i = 0; i < kMaxAclEntries; ++i) g_acls[i] = blob.entries[i];
    return true;
}

bool save_acls(Volume* vol) {
    if (!vol || !vol->mounted) return false;
    AclDbBlob blob{};
    blob.magic = 0x5441434Cu;
    blob.version = 1;
    for (size_t i = 0; i < kMaxAclEntries; ++i) blob.entries[i] = g_acls[i];
    FileHandle* h = nullptr;
    if (open(vol, kAclDbPath, OpenFlags::Write | OpenFlags::Create | OpenFlags::Truncate, &h) != Status::Ok) {
        return false;
    }
    size_t wr = 0;
    const Status st = write(vol, h, sizeof(blob), &blob, &wr);
    (void)close(vol, h);
    (void)sync(vol);
    return st == Status::Ok && wr == sizeof(blob);
}

bool check_acl(const Volume* vol, const FileRecord* record, uint32_t uid, uint32_t gid, uint8_t req_mask) {
    if (!vol || !record) return false;
    if (uid == 0) return true; // Kernel / SYSTEM root bypass
    if (!g_acls_loaded && find_path(vol, kAclDbPath) != nullptr) {
        // Defer disk load outside const helper if not loaded yet; fallback to record owner/world
    }
    uint8_t allowed = 0;
    uint8_t denied = 0;
    bool has_explicit = false;
    for (size_t i = 0; i < kMaxAclEntries; ++i) {
        if (!g_acls[i].in_use || g_acls[i].inode != record->inode) continue;
        if (g_acls[i].uid == uid || g_acls[i].gid == gid || g_acls[i].uid == 0xFFFFFFFFu) {
            has_explicit = true;
            allowed |= g_acls[i].allow_mask;
            denied |= g_acls[i].deny_mask;
        }
    }
    if ((denied & req_mask) != 0) return false;
    if (has_explicit) return (allowed & req_mask) == req_mask;

    if (record->owner_uid == uid || record->group_gid == gid) return true;
    if (record->world_readable && req_mask == kAclRead) return true;
    return false;
}

Status set_acl(Volume* vol, const char* path, uint32_t uid, uint32_t gid, uint8_t allow_mask, uint8_t deny_mask) {
    if (!vol || !path) return Status::InvalidArg;
    if (!vol->mounted) return Status::NotMounted;
    if (!g_acls_loaded) (void)load_acls(vol);
    const FileRecord* rec = find_path(vol, path);
    if (!rec) return Status::NotFound;

    int free_idx = -1;
    for (size_t i = 0; i < kMaxAclEntries; ++i) {
        if (g_acls[i].in_use && g_acls[i].inode == rec->inode && g_acls[i].uid == uid && g_acls[i].gid == gid) {
            g_acls[i].allow_mask = allow_mask;
            g_acls[i].deny_mask = deny_mask;
            (void)save_acls(vol);
            return Status::Ok;
        }
        if (!g_acls[i].in_use && free_idx < 0) free_idx = static_cast<int>(i);
    }
    if (free_idx < 0) return Status::TableFull;
    g_acls[free_idx] = {rec->inode, uid, gid, allow_mask, deny_mask, 1, 0};
    (void)save_acls(vol);
    return Status::Ok;
}

size_t list_acls(const Volume* vol, const char* path, AclEntry* out_entries, size_t max_entries) {
    if (!vol || !path || !out_entries || max_entries == 0) return 0;
    const FileRecord* rec = find_path(vol, path);
    if (!rec) return 0;
    size_t n = 0;
    for (size_t i = 0; i < kMaxAclEntries && n < max_entries; ++i) {
        if (g_acls[i].in_use && g_acls[i].inode == rec->inode) {
            out_entries[n++] = g_acls[i];
        }
    }
    return n;
}

uint64_t journal_seq_count() { return g_journal_seq; }
uint64_t journal_replay_count() { return g_journal_replays; }

Status open(Volume* vol, const char* path, OpenFlags flags, FileHandle** out_handle) {
    if (!vol || !path || !out_handle) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }
    if (!has_flag(flags, OpenFlags::Read) && !has_flag(flags, OpenFlags::Write)) {
        return Status::InvalidArg;
    }

    const FileRecord* existing = find_path(vol, path);
    if (!existing) {
        if (!has_flag(flags, OpenFlags::Create)) {
            return Status::NotFound;
        }
        // Create under parent directory if path has '/'
        uint32_t parent_inode = kRootInode;
        const char* base_name = path;
        size_t last_slash = 0;
        bool has_slash = false;
        for (size_t i = 0; path[i] != '\0'; ++i) {
            if (path[i] == '/') {
                last_slash = i;
                has_slash = true;
            }
        }
        if (has_slash) {
            char parent_path[kMaxPathLen];
            size_t copy_len = (last_slash == 0) ? 1 : last_slash;
            if (copy_len >= kMaxPathLen) {
                return Status::InvalidArg;
            }
            mem_copy(parent_path, path, copy_len);
            parent_path[copy_len] = '\0';
            const FileRecord* parent_rec = find_path(vol, parent_path);
            if (!parent_rec) {
                return Status::NotFound;
            }
            if (parent_rec->type != EntryType::Directory) {
                return Status::NotADirectory;
            }
            parent_inode = parent_rec->inode;
            base_name = path + last_slash + 1;
        }

        Status c_st = create_entry_internal(vol,
                                            parent_inode,
                                            base_name,
                                            EntryType::File,
                                            1,
                                            true,
                                            false,
                                            0,
                                            0);
        if (c_st != Status::Ok) {
            return c_st;
        }
        existing = find_record_const(vol, parent_inode, base_name);
        if (!existing) {
            return Status::IoError;
        }
        if ((starts_with_ci_path(path, "/users/") || starts_with_ci_path(path, "/programdata/")) &&
            (security::is_afu() || security::has_keybag())) {
            if (!security::is_afu()) {
                return Status::KeyLocked;
            }
            if (FileRecord* new_mut = find_by_inode_mut(vol, existing->inode)) {
                new_mut->encrypted = true;
                stamp_record_signature(*new_mut);
                vol->dirty = true;
            }
        }
    }

    if (existing->type == EntryType::Directory) {
        return Status::IsADirectory;
    }
    if (existing->encrypted && !security::is_afu()) {
        return Status::KeyLocked;
    }
    if (existing->system_sealed && has_flag(flags, OpenFlags::Write)) {
        return Status::AccessDenied;
    }
    if (!g_acls_loaded && find_path(vol, kAclDbPath) != nullptr && !cstr_eq(path, kAclDbPath)) {
        (void)load_acls(vol);
    }
    if (!cstr_eq(path, kAclDbPath)) {
        uint8_t req_acl = 0;
        if (has_flag(flags, OpenFlags::Read)) req_acl |= kAclRead;
        if (has_flag(flags, OpenFlags::Write)) req_acl |= kAclWrite;
        if (req_acl != 0 && !check_acl(vol, existing, g_eff_uid, g_eff_gid, req_acl)) {
            return Status::AccessDenied;
        }
    }

    FileRecord* rec_mut = find_by_inode_mut(vol, existing->inode);
    if (!rec_mut) {
        return Status::NotFound;
    }

    if (has_flag(flags, OpenFlags::Truncate) && has_flag(flags, OpenFlags::Write)) {
        rec_mut->size_bytes = 0;
        stamp_record_signature(*rec_mut);
        vol->dirty = true;
    }

    for (size_t i = 0; i < kMaxOpenHandles; ++i) {
        if (!vol->handles[i].in_use) {
            vol->handles[i].in_use = true;
            vol->handles[i].handle_id = static_cast<uint32_t>(i + 1);
            vol->handles[i].inode = rec_mut->inode;
            vol->handles[i].flags = flags;
            vol->handles[i].position = has_flag(flags, OpenFlags::Append) ? rec_mut->size_bytes : 0;
            *out_handle = &vol->handles[i];
            return Status::Ok;
        }
    }

    return Status::TableFull;
}

Status read(Volume* vol, FileHandle* handle, size_t size, void* out_buf, size_t* out_read) {
    if (out_read) {
        *out_read = 0;
    }
    if (!vol || !handle || !handle->in_use || (!out_buf && size > 0)) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }
    if (!has_flag(handle->flags, OpenFlags::Read)) {
        return Status::AccessDenied;
    }

    const FileRecord* rec = find_by_inode(vol, handle->inode);
    if (!rec) {
        return Status::NotFound;
    }
    uint8_t fmek[32]{};
    if (rec->encrypted && !security::copy_fmek_if_afu(fmek)) {
        return Status::KeyLocked;
    }
    if (handle->position >= rec->size_bytes || size == 0) {
        crypto::secure_zero(fmek, sizeof(fmek));
        return Status::Ok;
    }

    const uint64_t avail = rec->size_bytes - handle->position;
    const size_t to_read = (static_cast<uint64_t>(size) > avail) ? static_cast<size_t>(avail) : size;

    if (vol->device != nullptr) {
        trist::storage::Status st =
            vol->device->read_bytes(vol->base_offset + rec->data_offset + handle->position, to_read, out_buf);
        if (st != trist::storage::Status::Ok) {
            crypto::secure_zero(fmek, sizeof(fmek));
            return Status::IoError;
        }
    } else {
        mem_zero(out_buf, to_read);
    }

    if (rec->encrypted) {
        crypt_at_offset(*rec, fmek, handle->position, static_cast<uint8_t*>(out_buf), to_read);
    }
    crypto::secure_zero(fmek, sizeof(fmek));

    handle->position += to_read;
    if (out_read) {
        *out_read = to_read;
    }
    return Status::Ok;
}

Status write(Volume* vol, FileHandle* handle, size_t size, const void* in_buf, size_t* out_written) {
    if (out_written) {
        *out_written = 0;
    }
    if (!vol || !handle || !handle->in_use || (!in_buf && size > 0)) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }
    if (!has_flag(handle->flags, OpenFlags::Write)) {
        return Status::AccessDenied;
    }

    FileRecord* rec = find_by_inode_mut(vol, handle->inode);
    if (!rec) {
        return Status::NotFound;
    }
    if (rec->system_sealed) {
        return Status::AccessDenied;
    }
    if (vol->device != nullptr && vol->device->info().is_read_only()) {
        return Status::AccessDenied;
    }

    const uint64_t write_offset = has_flag(handle->flags, OpenFlags::Append) ? rec->size_bytes : handle->position;
    uint8_t fmek[32]{};
    if (rec->encrypted && !security::copy_fmek_if_afu(fmek)) {
        return Status::KeyLocked;
    }
    if (size > 0) {
        if (vol->device != nullptr) {
            const uint64_t end_addr = vol->base_offset + rec->data_offset + write_offset + size;
            if (end_addr > vol->device->info().total_bytes()) {
                crypto::secure_zero(fmek, sizeof(fmek));
                return Status::NoSpace;
            }
            if (rec->encrypted) {
                const auto* src = static_cast<const uint8_t*>(in_buf);
                uint8_t chunk[512]{};
                size_t done = 0;
                while (done < size) {
                    const size_t n = (size - done > sizeof(chunk)) ? sizeof(chunk) : (size - done);
                    for (size_t i = 0; i < n; ++i) chunk[i] = src[done + i];
                    crypt_at_offset(*rec, fmek, write_offset + done, chunk, n);
                    trist::storage::Status st =
                        vol->device->write_bytes(vol->base_offset + rec->data_offset + write_offset + done, n, chunk);
                    if (st != trist::storage::Status::Ok) {
                        crypto::secure_zero(chunk, sizeof(chunk));
                        crypto::secure_zero(fmek, sizeof(fmek));
                        return Status::IoError;
                    }
                    done += n;
                }
                crypto::secure_zero(chunk, sizeof(chunk));
            } else {
                trist::storage::Status st =
                    vol->device->write_bytes(vol->base_offset + rec->data_offset + write_offset, size, in_buf);
                if (st != trist::storage::Status::Ok) {
                    return Status::IoError;
                }
            }
        }
        crypto::secure_zero(fmek, sizeof(fmek));
        handle->position = write_offset + size;
        if (handle->position > rec->size_bytes) {
            rec->size_bytes = handle->position;
        }
        if (rec->data_offset + rec->size_bytes > vol->next_data_offset) {
            vol->next_data_offset = rec->data_offset + rec->size_bytes;
        }
        stamp_record_signature(*rec);
        vol->dirty = true;
        flush_journal_sector(vol, JournalOp::Write, rec, 2);
    }

    if (out_written) {
        *out_written = size;
    }
    return Status::Ok;
}

Status seek(Volume* vol, FileHandle* handle, uint64_t offset) {
    if (!vol || !handle || !handle->in_use) {
        return Status::InvalidArg;
    }
    if (!vol->mounted) {
        return Status::NotMounted;
    }
    const FileRecord* rec = find_by_inode(vol, handle->inode);
    if (!rec) {
        return Status::NotFound;
    }
    handle->position = offset;
    return Status::Ok;
}

Status close(Volume* vol, FileHandle* handle) {
    if (!vol || !handle || !handle->in_use) {
        return Status::InvalidArg;
    }
    handle->in_use = false;
    handle->handle_id = 0;
    handle->inode = kInvalidInode;
    handle->position = 0;
    return Status::Ok;
}

Status read_file_bytes(Volume* vol,
                       const char* path,
                       uint64_t offset,
                       size_t size,
                       void* out_buf,
                       size_t* out_read) {
    if (out_read) {
        *out_read = 0;
    }
    FileHandle* h = nullptr;
    Status st = open(vol, path, OpenFlags::Read, &h);
    if (st != Status::Ok) {
        return st;
    }
    st = seek(vol, h, offset);
    if (st == Status::Ok) {
        st = read(vol, h, size, out_buf, out_read);
    }
    (void)close(vol, h);
    return st;
}

const char* status_to_string(Status status) {
    switch (status) {
        case Status::Ok:            return "Ok";
        case Status::InvalidArg:    return "InvalidArg";
        case Status::NotMounted:    return "NotMounted";
        case Status::AlreadyMounted:return "AlreadyMounted";
        case Status::NotFound:      return "NotFound";
        case Status::AlreadyExists: return "AlreadyExists";
        case Status::NotADirectory: return "NotADirectory";
        case Status::IsADirectory:  return "IsADirectory";
        case Status::NoSpace:       return "NoSpace";
        case Status::AccessDenied:  return "AccessDenied";
        case Status::IoError:       return "IoError";
        case Status::BadSignature:  return "BadSignature";
        case Status::TableFull:     return "TableFull";
        case Status::Unsupported:   return "Unsupported";
        case Status::KeyLocked:     return "KeyLocked (BFU - Unlock required)";
        default:                    return "Unknown";
    }
}

} // namespace trist::fs
