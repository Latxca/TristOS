// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "fs.hpp"
#include "partitions.hpp"

namespace trist::fs {

namespace {

inline constexpr uint64_t kSuperblockOffset = 0;
inline constexpr uint64_t kDefaultDataStartOffset = sizeof(uint32_t) * 8 + sizeof(FileRecord) * kMaxFileRecords + 512;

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
    return Status::Ok;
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
    if (find_record_const(vol, found->parent_inode, new_name) != nullptr) return Status::AlreadyExists;

    FileRecord* rec = find_by_inode_mut(vol, found->inode);
    if (!rec) return Status::NotFound;
    cstr_copy_trunc(rec->name, kMaxNameLen, new_name);
    stamp_record_signature(*rec);
    vol->dirty = true;
    return Status::Ok;
}

Status delete_entry(Volume* vol, const char* path) {
    if (!vol || !path) return Status::InvalidArg;
    if (!vol->mounted) return Status::NotMounted;
    const FileRecord* found = find_path(vol, path);
    if (!found) return Status::NotFound;
    if (found->inode == kRootInode || found->system_sealed) return Status::AccessDenied;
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
    return Status::Ok;
}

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
    }

    if (existing->type == EntryType::Directory) {
        return Status::IsADirectory;
    }
    if (existing->system_sealed && has_flag(flags, OpenFlags::Write)) {
        return Status::AccessDenied;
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
    if (handle->position >= rec->size_bytes || size == 0) {
        return Status::Ok;
    }

    const uint64_t avail = rec->size_bytes - handle->position;
    const size_t to_read = (static_cast<uint64_t>(size) > avail) ? static_cast<size_t>(avail) : size;

    if (vol->device != nullptr) {
        trist::storage::Status st =
            vol->device->read_bytes(vol->base_offset + rec->data_offset + handle->position, to_read, out_buf);
        if (st != trist::storage::Status::Ok) {
            return Status::IoError;
        }
    } else {
        mem_zero(out_buf, to_read);
    }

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
    if (size > 0) {
        if (vol->device != nullptr) {
            const uint64_t end_addr = vol->base_offset + rec->data_offset + write_offset + size;
            if (end_addr > vol->device->info().total_bytes()) {
                return Status::NoSpace;
            }
            trist::storage::Status st =
                vol->device->write_bytes(vol->base_offset + rec->data_offset + write_offset, size, in_buf);
            if (st != trist::storage::Status::Ok) {
                return Status::IoError;
            }
        }
        handle->position = write_offset + size;
        if (handle->position > rec->size_bytes) {
            rec->size_bytes = handle->position;
        }
        if (rec->data_offset + rec->size_bytes > vol->next_data_offset) {
            vol->next_data_offset = rec->data_offset + rec->size_bytes;
        }
        stamp_record_signature(*rec);
        vol->dirty = true;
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
        default:                    return "Unknown";
    }
}

} // namespace trist::fs
