// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::power {

struct BatteryStatus {
    bool acpi_fadt_found;
    bool ec_present;
    bool battery_present;
    bool ac_online;
    uint8_t charge_percent;
    uint16_t design_mwh;
    uint16_t ac_watts;
    uint32_t pm1a_cnt_port;
    uint16_t slp_typa;
};

void init(uint64_t boot_info_ptr);
void refresh();
const BatteryStatus& status();
void show_status();

// Performs real ACPI FADT S5 power-off on laptops/desktops (with QEMU fallback).
[[noreturn]] void acpi_power_off();

// Performs ACPI RESET_REG / 0xCF9 / 8042 system reboot.
[[noreturn]] void reboot();

} // namespace trist::drivers::power
