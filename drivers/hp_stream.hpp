// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::hp_stream {

struct PlatformProfile {
    bool is_hp_stream_14;
    bool is_gemini_lake;
    bool is_celeron_n4000;
    bool dptf_present;
    bool thermal_msr_supported;
    uint16_t base_mhz;
    uint16_t max_burst_mhz;
    uint16_t cache_kb;
    int16_t package_temp_c;
    uint8_t core_count;
};

void probe();
const PlatformProfile& profile();
void show_summary();

} // namespace trist::drivers::hp_stream
