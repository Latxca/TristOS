// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "storage.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::uefi_esp {

// Formats an EFI System Partition (FAT32 for >= 66000 sectors, FAT16 fallback
// for tiny test images) and writes /EFI/BOOT/BOOTX64.EFI + /EFI/TRISTOS/KERNEL.BIN.
bool format_and_populate(trist::storage::BlockDevice* dev,
                         uint64_t part_start_lba,
                         uint64_t part_sectors,
                         const uint8_t* efi_loader,
                         size_t efi_size,
                         const uint8_t* kernel_bin,
                         size_t kernel_size);

} // namespace trist::uefi_esp
