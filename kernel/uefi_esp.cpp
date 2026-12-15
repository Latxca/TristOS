// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "uefi_esp.hpp"

namespace trist::uefi_esp {
namespace {

inline constexpr uint32_t kFat32Eoc = 0x0FFFFFFFu;
inline constexpr uint16_t kFat16Eoc = 0xFFFFu;

void zero_sec(uint8_t sec[512]) {
    for (int i = 0; i < 512; ++i) sec[i] = 0;
}
void wr16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}
void wr32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v & 0xFFu);
    p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

void init_dir_entry(uint8_t* ent,
                    const char name11[11],
                    uint8_t attr,
                    uint32_t first_cluster,
                    uint32_t file_size) {
    for (int i = 0; i < 32; ++i) ent[i] = 0;
    for (int i = 0; i < 11; ++i) ent[i] = static_cast<uint8_t>(name11[i]);
    ent[11] = attr;
    wr16(ent + 20, static_cast<uint16_t>((first_cluster >> 16) & 0xFFFFu));
    wr16(ent + 26, static_cast<uint16_t>(first_cluster & 0xFFFFu));
    wr32(ent + 28, file_size);
}

void init_dot_dotdot(uint8_t sec[512], uint32_t self_clus, uint32_t parent_clus) {
    init_dir_entry(sec + 0,  ".          ", 0x10, self_clus, 0);
    init_dir_entry(sec + 32, "..         ", 0x10, parent_clus, 0);
}

} // namespace

bool format_and_populate(trist::storage::BlockDevice* dev,
                         uint64_t part_start_lba,
                         uint64_t part_sectors,
                         const uint8_t* efi_loader,
                         size_t efi_size,
                         const uint8_t* kernel_bin,
                         size_t kernel_size) {
    if (!dev || part_sectors < 2048 || !efi_loader || efi_size == 0 || !kernel_bin || kernel_size == 0) {
        return false;
    }

    // Use strict FAT32 whenever partition fits >= 65525 512-byte clusters (~34 MiB);
    // fall back to FAT16 for small virtual test disks.
    const bool use_fat32 = (part_sectors >= 66600ULL);
    const uint32_t sec_per_clus = 1;
    const uint32_t reserved_secs = use_fat32 ? 32u : 4u;
    const uint32_t num_fats = 2u;
    const uint32_t root_dir_secs = use_fat32 ? 0u : 32u; // 512 entries * 32B / 512B

    uint32_t fat_secs = 0;
    if (use_fat32) {
        const uint64_t est_clus = part_sectors - reserved_secs;
        fat_secs = static_cast<uint32_t>((est_clus + 127u) / 128u);
    } else {
        const uint64_t est_clus = part_sectors - reserved_secs - root_dir_secs;
        fat_secs = static_cast<uint32_t>((est_clus + 255u) / 256u);
    }

    const uint64_t fat1_lba = part_start_lba + reserved_secs;
    const uint64_t fat2_lba = fat1_lba + fat_secs;
    const uint64_t root16_lba = fat2_lba + fat_secs;
    const uint64_t data_lba = root16_lba + root_dir_secs;

    if (data_lba >= part_start_lba + part_sectors) return false;
    const uint32_t avail_clusters = static_cast<uint32_t>((part_start_lba + part_sectors) - data_lba);

    const uint32_t efi_clus_cnt = static_cast<uint32_t>((efi_size + 511u) / 512u);
    const uint32_t kern_clus_cnt = static_cast<uint32_t>((kernel_size + 511u) / 512u);

    // Cluster layout:
    // FAT32: 2 = "/", 3 = "/EFI", 4 = "/EFI/BOOT", 5 = "/EFI/TRISTOS", 6.. = BOOTX64.EFI, next = KERNEL.BIN
    // FAT16: fixed root dir; 2 = "/EFI", 3 = "/EFI/BOOT", 4 = "/EFI/TRISTOS", 5.. = BOOTX64.EFI, next = KERNEL.BIN
    const uint32_t root_clus = use_fat32 ? 2u : 0u;
    const uint32_t efi_dir_clus = use_fat32 ? 3u : 2u;
    const uint32_t boot_dir_clus = use_fat32 ? 4u : 3u;
    const uint32_t tristos_dir_clus = use_fat32 ? 5u : 4u;
    const uint32_t efi_file_clus = use_fat32 ? 6u : 5u;
    const uint32_t kern_file_clus = efi_file_clus + efi_clus_cnt;
    const uint32_t last_used_clus = kern_file_clus + kern_clus_cnt - 1u;
    if (last_used_clus >= avail_clusters + 2u) return false;

    uint8_t sec[512]{};

    // 1. Zero reserved + FAT + directory metadata sectors
    zero_sec(sec);
    const uint64_t zero_end = (data_lba - part_start_lba) + (last_used_clus - 1u);
    (void)zero_end;
    for (uint32_t s = 0; s < reserved_secs + num_fats * fat_secs + root_dir_secs; ++s) {
        if (dev->write_blocks(part_start_lba + s, 1, sec) != trist::storage::Status::Ok) return false;
    }

    // 2. Write VBR (LBA 0 of partition) + Backup VBR (LBA 6 for FAT32)
    zero_sec(sec);
    sec[0] = 0xEBu; sec[1] = 0x58u; sec[2] = 0x90u;
    const char* oem = "MSWIN4.1";
    for (int i = 0; i < 8; ++i) sec[3 + i] = static_cast<uint8_t>(oem[i]);
    wr16(sec + 11, 512u);
    sec[13] = static_cast<uint8_t>(sec_per_clus);
    wr16(sec + 14, static_cast<uint16_t>(reserved_secs));
    sec[16] = static_cast<uint8_t>(num_fats);
    wr16(sec + 17, use_fat32 ? 0u : 512u);
    wr16(sec + 19, (!use_fat32 && part_sectors < 65536ULL) ? static_cast<uint16_t>(part_sectors) : 0u);
    sec[21] = 0xF8u; // Fixed media
    wr16(sec + 22, use_fat32 ? 0u : static_cast<uint16_t>(fat_secs));
    wr16(sec + 24, 63u);
    wr16(sec + 26, 255u);
    wr32(sec + 28, static_cast<uint32_t>(part_start_lba));
    wr32(sec + 32, (use_fat32 || part_sectors >= 65536ULL) ? static_cast<uint32_t>(part_sectors) : 0u);

    if (use_fat32) {
        wr32(sec + 36, fat_secs);
        wr16(sec + 40, 0u);
        wr16(sec + 42, 0u);
        wr32(sec + 44, root_clus);
        wr16(sec + 48, 1u); // FSInfo
        wr16(sec + 50, 6u); // Backup boot sector
        sec[64] = 0x80u;
        sec[66] = 0x29u;
        wr32(sec + 67, 0x54525354u);
        const char* vol_lbl = "TRISTOS ESP";
        for (int i = 0; i < 11; ++i) sec[71 + i] = static_cast<uint8_t>(vol_lbl[i]);
        const char* fs_type = "FAT32   ";
        for (int i = 0; i < 8; ++i) sec[82 + i] = static_cast<uint8_t>(fs_type[i]);
    } else {
        sec[36] = 0x80u;
        sec[38] = 0x29u;
        wr32(sec + 39, 0x54525354u);
        const char* vol_lbl = "TRISTOS ESP";
        for (int i = 0; i < 11; ++i) sec[43 + i] = static_cast<uint8_t>(vol_lbl[i]);
        const char* fs_type = "FAT16   ";
        for (int i = 0; i < 8; ++i) sec[54 + i] = static_cast<uint8_t>(fs_type[i]);
    }
    sec[510] = 0x55u; sec[511] = 0xAAu;
    if (dev->write_blocks(part_start_lba, 1, sec) != trist::storage::Status::Ok) return false;
    if (use_fat32) {
        if (dev->write_blocks(part_start_lba + 6, 1, sec) != trist::storage::Status::Ok) return false;

        // FSInfo at LBA 1
        zero_sec(sec);
        wr32(sec + 0, 0x41615252u);
        wr32(sec + 484, 0x61417272u);
        wr32(sec + 488, avail_clusters - (last_used_clus - 1u));
        wr32(sec + 492, last_used_clus + 1u);
        sec[510] = 0x55u; sec[511] = 0xAAu;
        if (dev->write_blocks(part_start_lba + 1, 1, sec) != trist::storage::Status::Ok) return false;
    }

    // 3. Populate FAT1 and FAT2 sector-by-sector (cluster entries 0..last_used_clus)
    const uint32_t entries_per_sec = use_fat32 ? 128u : 256u;
    const uint32_t max_fat_secs_needed = (last_used_clus / entries_per_sec) + 1u;
    auto fat_val = [&](uint32_t clus) -> uint32_t {
        if (clus == 0) return use_fat32 ? 0x0FFFFFF8u : 0xFFF8u;
        if (clus == 1) return use_fat32 ? kFat32Eoc : kFat16Eoc;
        if (clus <= tristos_dir_clus) return use_fat32 ? kFat32Eoc : kFat16Eoc;
        if (clus >= efi_file_clus && clus < efi_file_clus + efi_clus_cnt - 1u) return clus + 1u;
        if (clus == efi_file_clus + efi_clus_cnt - 1u) return use_fat32 ? kFat32Eoc : kFat16Eoc;
        if (clus >= kern_file_clus && clus < kern_file_clus + kern_clus_cnt - 1u) return clus + 1u;
        if (clus == kern_file_clus + kern_clus_cnt - 1u) return use_fat32 ? kFat32Eoc : kFat16Eoc;
        return 0u;
    };

    for (uint32_t s = 0; s < max_fat_secs_needed; ++s) {
        zero_sec(sec);
        for (uint32_t idx = 0; idx < entries_per_sec; ++idx) {
            const uint32_t clus = s * entries_per_sec + idx;
            if (clus > last_used_clus) break;
            const uint32_t v = fat_val(clus);
            if (use_fat32) wr32(sec + idx * 4u, v);
            else wr16(sec + idx * 2u, static_cast<uint16_t>(v));
        }
        if (dev->write_blocks(fat1_lba + s, 1, sec) != trist::storage::Status::Ok) return false;
        if (dev->write_blocks(fat2_lba + s, 1, sec) != trist::storage::Status::Ok) return false;
    }

    auto write_cluster = [&](uint32_t clus, const uint8_t* data) -> bool {
        const uint64_t lba = data_lba + static_cast<uint64_t>(clus - 2u);
        return dev->write_blocks(lba, 1, data) == trist::storage::Status::Ok;
    };

    // 4. Write Directory Clusters: /, /EFI, /EFI/BOOT, /EFI/TRISTOS
    zero_sec(sec);
    init_dir_entry(sec + 0, "EFI        ", 0x10, efi_dir_clus, 0);
    if (use_fat32) {
        if (!write_cluster(root_clus, sec)) return false;
    } else {
        if (dev->write_blocks(root16_lba, 1, sec) != trist::storage::Status::Ok) return false;
    }

    zero_sec(sec);
    init_dot_dotdot(sec, efi_dir_clus, root_clus);
    init_dir_entry(sec + 64, "BOOT       ", 0x10, boot_dir_clus, 0);
    init_dir_entry(sec + 96, "TRISTOS    ", 0x10, tristos_dir_clus, 0);
    if (!write_cluster(efi_dir_clus, sec)) return false;

    zero_sec(sec);
    init_dot_dotdot(sec, boot_dir_clus, efi_dir_clus);
    init_dir_entry(sec + 64, "BOOTX64 EFI", 0x20, efi_file_clus, static_cast<uint32_t>(efi_size));
    if (!write_cluster(boot_dir_clus, sec)) return false;

    zero_sec(sec);
    init_dot_dotdot(sec, tristos_dir_clus, efi_dir_clus);
    init_dir_entry(sec + 64, "KERNEL  BIN", 0x20, kern_file_clus, static_cast<uint32_t>(kernel_size));
    if (!write_cluster(tristos_dir_clus, sec)) return false;

    // 5. Write /EFI/BOOT/BOOTX64.EFI and /EFI/TRISTOS/KERNEL.BIN cluster payloads
    auto write_payload = [&](uint32_t start_clus, uint32_t cnt, const uint8_t* src, size_t len) -> bool {
        for (uint32_t c = 0; c < cnt; ++c) {
            zero_sec(sec);
            const size_t off = static_cast<size_t>(c) * 512u;
            const size_t rem = (off < len) ? (len - off) : 0u;
            const size_t n = (rem < 512u) ? rem : 512u;
            for (size_t i = 0; i < n; ++i) sec[i] = src[off + i];
            if (!write_cluster(start_clus + c, sec)) return false;
        }
        return true;
    };

    if (!write_payload(efi_file_clus, efi_clus_cnt, efi_loader, efi_size)) return false;
    if (!write_payload(kern_file_clus, kern_clus_cnt, kernel_bin, kernel_size)) return false;

    return dev->flush() == trist::storage::Status::Ok;
}

} // namespace trist::uefi_esp
