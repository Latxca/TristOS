// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "storage.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::partitions {

inline constexpr uint16_t kMbrSignature = 0xAA55u;
inline constexpr size_t   kMbrBootstrapBytes = 446;
inline constexpr size_t   kMaxMbrPartitions = 4;
inline constexpr uint64_t kDefaultBootReserveSectors = 2048ULL; // 1 MiB boot/kernel region (LBA 0..2047)

// Standard MBR partition types
inline constexpr uint8_t kTypeEmpty       = 0x00u;
inline constexpr uint8_t kTypeFat16       = 0x06u;
inline constexpr uint8_t kTypeNtfsTristFs = 0x07u;
inline constexpr uint8_t kTypeFat32Lba    = 0x0Cu;
inline constexpr uint8_t kTypeLinux       = 0x83u;
inline constexpr uint8_t kTypeGptProtect  = 0xEEu;
inline constexpr uint8_t kTypeEfiSystem   = 0xEFu;

struct MbrEntry {
    uint8_t  boot_indicator; // 0x80 = active/bootable
    uint8_t  start_chs[3];
    uint8_t  type;
    uint8_t  end_chs[3];
    uint32_t start_lba;
    uint32_t sector_count;
} __attribute__((packed));

static_assert(sizeof(MbrEntry) == 16, "MBR entry must be 16 bytes");

struct MbrSector {
    uint8_t  bootstrap[446];
    MbrEntry entries[4];
    uint16_t signature;
} __attribute__((packed));

static_assert(sizeof(MbrSector) == 512, "MBR sector must be 512 bytes");

struct GptHeader {
    char     signature[8]; // "EFI PART"
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc32;
    uint32_t reserved;
    uint64_t current_lba;
    uint64_t backup_lba;
    uint64_t first_usable_lba;
    uint64_t last_usable_lba;
    uint8_t  disk_guid[16];
    uint64_t partition_entry_lba;
    uint32_t num_partition_entries;
    uint32_t sizeof_partition_entry;
    uint32_t partition_array_crc32;
} __attribute__((packed));

struct GptPartitionInfo {
    bool     in_use;
    uint32_t index;
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t sector_count() const { return (last_lba >= first_lba) ? (last_lba - first_lba + 1ULL) : 0ULL; }
    char     name[36];
};

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    IoError,
    NoMbr,
    GptDetected,
    InvalidSlot,
    OverlapOrOutOfRange,
    SlotOccupied,
    SlotEmpty,
    Unsupported
};

// MBR operations
Status read_mbr(trist::storage::BlockDevice* dev, MbrSector* out_mbr);
Status write_mbr(trist::storage::BlockDevice* dev, const MbrSector& mbr);
Status init_blank_mbr(trist::storage::BlockDevice* dev, bool preserve_bootstrap);
bool   is_gpt_protective_mbr(const MbrSector& mbr);

Status create_mbr_partition(trist::storage::BlockDevice* dev,
                            uint8_t slot,
                            uint8_t type,
                            uint64_t start_lba,
                            uint64_t sector_count,
                            bool bootable);
Status delete_mbr_partition(trist::storage::BlockDevice* dev, uint8_t slot);
Status set_active_partition(trist::storage::BlockDevice* dev, uint8_t slot);
Status find_free_span(trist::storage::BlockDevice* dev,
                      uint64_t min_start_lba,
                      uint64_t* out_start_lba,
                      uint64_t* out_sector_count);
Status format_mbr_partition_tristfs(trist::storage::BlockDevice* dev, uint8_t slot);
Status format_gpt_partition_tristfs(trist::storage::BlockDevice* dev, uint32_t gpt_index);
Status format_drive_raw_tristfs(trist::storage::BlockDevice* dev);
Status create_partition_and_format_tristfs(trist::storage::BlockDevice* dev,
                                           uint8_t slot,
                                           uint64_t size_mb,
                                           bool bootable,
                                           bool init_if_no_mbr = true);
Status create_gpt_tristfs_drive(trist::storage::BlockDevice* dev, uint64_t esp_mb = 64);

// GPT inspection & creation
Status read_gpt_partitions(trist::storage::BlockDevice* dev,
                           GptPartitionInfo* out_list,
                           size_t max_entries,
                           size_t* out_count);

// Creates Protective MBR + Primary/Backup GPT with:
//   Partition 1: EFI System Partition (FAT32 ESP) starting at LBA 2048
//   Partition 2: TristFS system partition for T:
Status create_gpt_dual_layout(trist::storage::BlockDevice* dev,
                              uint64_t esp_sectors,
                              uint64_t* out_esp_start_lba,
                              uint64_t* out_tristfs_start_lba,
                              uint64_t* out_tristfs_sectors);

const char* type_name(uint8_t type);
const char* status_to_string(Status st);

// Interactive DISKPART CLI
void run_diskpart_cli();

} // namespace trist::partitions
