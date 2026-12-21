// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// On-disk layout & MST/runlist specification referenced from DevToolsandStuff/ntfs-3g-edge.

#pragma once

#include "storage.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::ntfs {

inline constexpr size_t kMaxNameLen = 64;
inline constexpr size_t kMaxDirEntries = 64;
inline constexpr size_t kMaxProbeTargets = 8;

struct VolumeInfo {
    bool valid;
    uint16_t bytes_per_sector;
    uint32_t cluster_size;
    uint32_t mft_record_size;
    uint32_t index_block_size;
    uint64_t total_sectors;
    uint64_t total_bytes;
    uint64_t mft_lcn;
    uint64_t volume_serial;
    uint8_t major_ver;
    uint8_t minor_ver;
    char label[32];
};

struct Volume {
    bool mounted;
    trist::storage::BlockDevice* device;
    uint64_t partition_offset_bytes;
    VolumeInfo info;
};

struct DirEntry {
    char name[kMaxNameLen];
    uint64_t mft_record;
    uint64_t file_size;
    bool is_directory;
    bool hidden_or_system;
};

struct PartitionProbe {
    trist::storage::BlockDevice* device;
    uint64_t offset_bytes;
    uint64_t size_bytes;
    uint8_t mbr_slot; // 0xFF if raw/GPT
    VolumeInfo info;
};

struct StatInfo {
    bool valid;
    bool is_directory;
    bool is_resident;
    uint32_t dos_attributes;
    uint64_t mft_record;
    uint64_t file_size;
    uint64_t created_filetime;
    uint64_t modified_filetime;
    uint16_t stream_count;
    bool has_security_descriptor;
};

bool probe(trist::storage::BlockDevice* dev, uint64_t partition_offset_bytes, VolumeInfo* out_info);
bool mount(Volume* vol, trist::storage::BlockDevice* dev, uint64_t partition_offset_bytes);
void unmount(Volume* vol);

bool list_directory(Volume* vol, const char* path, DirEntry* out_entries, size_t max_entries, size_t* out_count);
bool read_file(Volume* vol, const char* path, uint64_t offset, size_t max_bytes, void* out_buf, size_t* out_read);
bool stat_file(Volume* vol, const char* path, StatInfo* out_stat);
bool count_free_clusters(Volume* vol, uint64_t* out_free_clusters);
bool write_resident_file(Volume* vol, const char* path, const void* in_buf, size_t size);
bool write_file(Volume* vol, const char* path, uint64_t offset, const void* in_buf, size_t size);
bool create_file(Volume* vol, const char* path, bool is_directory);
bool delete_file(Volume* vol, const char* path);
size_t scan_partitions(PartitionProbe out[kMaxProbeTargets]);

} // namespace trist::ntfs
