// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"
#include "storage.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::installer {

inline constexpr size_t kMaxInstallTargets = 8;

struct DriveProbe {
    trist::storage::BlockDevice* device;
    bool has_tristos;
    bool legacy_offset_zero;
    bool has_users_db;
    bool has_ntfs;
    uint32_t record_count;
    char detected_version[32];
    char ntfs_label[32];
};

// Captures UEFI BOOTX64.EFI & KERNEL.BIN payloads staged in RAM by efi_main.cpp
void capture_boot_images(uint64_t boot_info_ptr);
bool uefi_esp_images_ready();

// Returns true when booted from Live ISO/DVD/USB (Lite Mode) or when no internal
// drive currently holds an installed TristOS system.
bool is_lite_mode_boot();
bool running_in_lite_mode();
void set_lite_mode_active(bool active);

// Scans all non-RAMDisk storage devices for empty vs existing TristOS installs
size_t scan_internal_drives(DriveProbe out[kMaxInstallTargets]);

// Populates standard TristOS system tree on a formatted volume (shared by installer & live boot)
void populate_system_tree(trist::fs::Volume* vol);
void write_ring3_sysprobe(trist::fs::Volume* vol);

// Runs the interactive Lite Mode boot wizard (returns true to continue into Lite Mode desktop/shell)
bool run_lite_mode_wizard();

// Interactive setup.texe entry point (can also be launched from Lite Mode Desktop or tristcmd)
void run_setup_wizard();

} // namespace trist::installer
