// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#pragma once

#include <cstdint>
#include "devices.hpp"

namespace trist {

struct SystemSettings {
    uint8_t vga_attr = 0x07;          // Default light gray on black
    int8_t utc_offset_hours = -6;      // CST default (adjustable in setup/settings)
    bool auto_sync_clock = true;
    bool secure_boot_strict = true;
    bool firewall_enabled = true;
    bool defender_realtime = true;
    bool camera_cutoff = true;
    bool microphone_cutoff = true;
    // Federal Law & Regional Age Assurance defaults (US COPPA / Sec. 508 / CA AB 1043 / UK OSA)
    bool telemetry_enabled = false;
    bool section508_high_contrast = false;
    bool coppa_parental_gate = true;
    bool regional_age_api_enabled = true;
    char hostname[32] = "TRISTOS-X64";
    char prompt_prefix[16] = "T:\\>";
};

SystemSettings& get_settings();
void settings_init();
void settings_show_summary();
void settings_app();

} // namespace trist
