// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "storage.hpp"

#include <stddef.h>
#include <stdint.h>

namespace trist::fs {

inline constexpr uint32_t kRootInode = 1;
inline constexpr uint32_t kInvalidInode = 0;
inline constexpr size_t kMaxNameLen = 64;
inline constexpr size_t kMaxPathLen = 256;
inline constexpr size_t kMaxFileRecords = 256;
inline constexpr size_t kMaxOpenHandles = 64;
inline constexpr size_t kSignatureSize = 32;
inline constexpr size_t kMaxAclEntries = 64;

inline constexpr uint8_t kAclRead   = 1u << 0;
inline constexpr uint8_t kAclWrite  = 1u << 1;
inline constexpr uint8_t kAclExec   = 1u << 2;
inline constexpr uint8_t kAclDelete = 1u << 3;

struct AclEntry {
    uint32_t inode;
    uint32_t uid;
    uint32_t gid;
    uint8_t allow_mask;
    uint8_t deny_mask;
    uint8_t in_use;
    uint8_t reserved;
};
inline constexpr uint32_t kVolumeMagic = 0x54525354u; // Legacy "TRST" (v1)
inline constexpr uint32_t kHybridMagic = 0x54525332u; // TristFS 2.0 "TRS2" (FAT32+NTFS Hybrid)
inline constexpr uint64_t kInstalledPartitionOffset = 512ULL * 512ULL; // LBA 512 (leaves LBA 0..511 for boot+kernel)
inline constexpr size_t kMaxFatClusters = 2048;
inline constexpr uint32_t kFatFreeCluster = 0x00000000u;
inline constexpr uint32_t kFatEocCluster  = 0x0FFFFFFFu;
inline constexpr uint32_t kDosAttrReadOnly = 0x01u;
inline constexpr uint32_t kDosAttrHidden   = 0x02u;
inline constexpr uint32_t kDosAttrSystem   = 0x04u;
inline constexpr uint32_t kDosAttrDir      = 0x10u;
inline constexpr uint32_t kDosAttrArchive  = 0x20u;

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    NotMounted,
    AlreadyMounted,
    NotFound,
    AlreadyExists,
    NotADirectory,
    IsADirectory,
    NoSpace,
    AccessDenied,
    IoError,
    BadSignature,
    TableFull,
    Unsupported,
    KeyLocked
};

enum class EntryType : uint8_t {
    None = 0,
    File,
    Directory,
    AppData
};

enum class OpenFlags : uint32_t {
    None = 0,
    Read = 1u << 0,
    Write = 1u << 1,
    Create = 1u << 2,
    Truncate = 1u << 3,
    Append = 1u << 4
};

constexpr OpenFlags operator|(OpenFlags a, OpenFlags b) {
    return static_cast<OpenFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

constexpr OpenFlags operator&(OpenFlags a, OpenFlags b) {
    return static_cast<OpenFlags>(static_cast<uint32_t>(a) & static_cast<uint32_t>(b));
}

constexpr bool has_flag(OpenFlags flags, OpenFlags test) {
    return (static_cast<uint32_t>(flags) & static_cast<uint32_t>(test)) != 0;
}

struct FileRecord {
    uint32_t inode;
    uint32_t parent_inode;
    EntryType type;
    uint16_t version;
    uint32_t owner_uid;
    uint32_t group_gid;
    uint64_t size_bytes;
    uint64_t data_offset;
    uint32_t first_cluster;    // FAT32 cluster chain head (0 = none)
    uint32_t cluster_count;    // Total allocated clusters in chain
    uint32_t dos_attributes;   // NTFS/FAT DOS attribute bits
    uint32_t mft_seq;          // NTFS MFT sequence number
    bool world_readable;
    bool system_sealed;
    bool encrypted;
    bool in_use;
    char name[kMaxNameLen];
    uint8_t integrity_sig[kSignatureSize];
};

struct FileHandle {
    uint32_t handle_id;
    uint32_t inode;
    uint64_t position;
    OpenFlags flags;
    bool in_use;
};

struct VolumeStats {
    bool mounted;
    bool hybrid_fat32_ntfs;
    uint32_t cluster_size;
    uint32_t total_clusters;
    uint32_t free_clusters;
    uint32_t used_mft_records;
    uint32_t total_mft_records;
    uint32_t durable_acls;
    uint64_t journal_seq;
    uint64_t journal_replays;
};

struct Volume {
    uint32_t magic;
    bool mounted;
    bool dirty;
    bool hybrid_fat32_ntfs;
    uint32_t next_inode;
    uint64_t base_offset;
    uint64_t data_start_offset;
    uint64_t next_data_offset;
    uint32_t cluster_size;
    uint32_t total_clusters;
    uint32_t free_clusters;
    uint32_t record_count;
    trist::storage::BlockDevice* device;
    FileRecord records[kMaxFileRecords];
    uint32_t fat32_table[kMaxFatClusters];
    uint8_t ntfs_bitmap[kMaxFatClusters / 8];
    FileHandle handles[kMaxOpenHandles];
};

// Block device binding, formatting, mount & flush lifecycle
Status bind_device(Volume* vol, trist::storage::BlockDevice* device);
Status format(Volume* vol, trist::storage::BlockDevice* device = nullptr, uint64_t base_offset = 0);
Status format_drive(Volume* vol, trist::storage::BlockDevice* device, bool create_partition = true, bool gpt = false);
Status make_partition(trist::storage::BlockDevice* device, uint8_t slot, uint64_t size_mb, bool bootable, bool format_as_tristfs = true);
Status mount(Volume* vol, trist::storage::BlockDevice* device = nullptr);
Status mount_at_offset(Volume* vol, trist::storage::BlockDevice* device, uint64_t base_offset);
Status sync(Volume* vol);
Status unmount(Volume* vol);

// Directory & file creation API (matches main.cpp usage)
Status create_directory(Volume* vol,
                        uint32_t parent_inode,
                        const char* name,
                        uint32_t owner_uid,
                        uint32_t group_gid);

Status create(Volume* vol,
              const char* name,
              uint16_t version,
              bool world_readable);

Status create_owned(Volume* vol,
                    uint32_t parent_inode,
                    const char* name,
                    uint16_t version,
                    bool world_readable,
                    bool system_sealed,
                    uint32_t owner_uid,
                    uint32_t group_gid);

Status create_app_data(Volume* vol,
                       uint32_t parent_inode,
                       const char* app_name,
                       uint16_t version,
                       uint32_t group_gid);

// Lookup & integrity verification API
const FileRecord* find(const Volume* vol, const char* name);
const FileRecord* find_child(const Volume* vol, uint32_t parent_inode, const char* name);
const FileRecord* find_path(const Volume* vol, const char* path);
bool verify_signature(const Volume* vol, const FileRecord* record);
Status rename_entry(Volume* vol, const char* path, const char* new_name);
Status delete_entry(Volume* vol, const char* path);
Status set_encrypted(Volume* vol, const char* path, bool encrypted);

// Durable ACL storage & enforcement (/TristOS/Config/acls.db) and WAL telemetry
void set_effective_identity(uint32_t uid, uint32_t gid);
Status set_acl(Volume* vol, const char* path, uint32_t uid, uint32_t gid, uint8_t allow_mask, uint8_t deny_mask);
bool check_acl(const Volume* vol, const FileRecord* record, uint32_t uid, uint32_t gid, uint8_t req_mask);
size_t list_acls(const Volume* vol, const char* path, AclEntry* out_entries, size_t max_entries);
bool load_acls(Volume* vol);
bool save_acls(Volume* vol);
uint64_t journal_seq_count();
uint64_t journal_replay_count();
bool get_volume_stats(const Volume* vol, VolumeStats* out_stats);

// Handle-based file read/write/seek/close for binaries (.texe) and data files
Status open(Volume* vol, const char* path, OpenFlags flags, FileHandle** out_handle);
Status read(Volume* vol, FileHandle* handle, size_t size, void* out_buf, size_t* out_read);
Status write(Volume* vol, FileHandle* handle, size_t size, const void* in_buf, size_t* out_written);
Status seek(Volume* vol, FileHandle* handle, uint64_t offset);
Status close(Volume* vol, FileHandle* handle);

// Read-all helper convenient for .texe loaders and config/lang files
Status read_file_bytes(Volume* vol,
                       const char* path,
                       uint64_t offset,
                       size_t size,
                       void* out_buf,
                       size_t* out_read);

const char* status_to_string(Status status);

} // namespace trist::fs
