// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::platform_intel_dell {

enum class DellFamily : uint8_t {
    None = 0,
    OptiPlex,
    Latitude,
    Precision,
    Xps,
    Inspiron,
    Vostro,
    PowerEdge,
    OtherDell
};

struct PlatformInfo {
    bool is_intel_cpu;
    bool is_intel_board_or_pch;
    bool is_dell_pc;
    bool is_dell_laptop;
    DellFamily dell_family;

    uint8_t cpu_family;
    uint8_t cpu_model;
    uint16_t pch_device_id;
    char cpu_arch_name[32];
    char pch_name[48];
    char oem_model_summary[64];

    // Intel Board Chipset Subsystems (PCI)
    bool has_mei;
    bool has_smbus;
    bool has_serial_io;
    bool has_dptf_thermal;
    bool has_ahci;
    bool has_nvme;
    bool has_vmd_raid;

    // Clocks & Thermals (Intel DTS + TJMAX)
    uint16_t base_mhz;
    uint16_t turbo_max_mhz;
    uint8_t tjmax_c;
    int16_t pkg_temp_c;
    bool thermal_valid;
};

void probe();
const PlatformInfo& info();
void show_summary();

} // namespace trist::drivers::platform_intel_dell
