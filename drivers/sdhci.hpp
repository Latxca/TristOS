// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "../storage.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::sdhci {

struct ControllerInfo {
    bool present;
    bool initialized;
    bool is_emmc;
    bool card_inserted;
    bool high_capacity;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint64_t total_sectors;
};

// Probes PCI SD Host Controllers (class 0x08/0x05, including Intel Gemini Lake
// 8086:31CC 32 GB eMMC & 8086:31CA SD card reader) and registers active
// BlockDevices in trist::storage.
size_t probe_and_register();

// Returns primary internal eMMC BlockDevice if detected, or nullptr.
trist::storage::BlockDevice* primary_emmc();

// Returns removable SD card reader BlockDevice if card is present, or nullptr.
trist::storage::BlockDevice* primary_sd();

size_t controller_count();
const ControllerInfo* get_controller(size_t index);

} // namespace trist::drivers::sdhci
