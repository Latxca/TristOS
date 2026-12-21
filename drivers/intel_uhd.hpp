// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::intel_uhd {

enum class GpuGen : uint8_t {
    Generic = 0,
    Gen7_8_HD,
    Gen9_UHD,
    Gen11_Iris,
    Gen12_IrisXe,
    Arc_DG1,
    Arc_Alchemist,
    Arc_Battlemage
};

struct DisplayState {
    bool present;
    bool is_discrete_gpu;
    bool pipe_a_active;
    bool pipe_b_active;
    bool hdmi_connected;
    GpuGen generation;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint64_t lmem_bar_base;
    uint32_t panel_width;
    uint32_t panel_height;
    uint32_t stolen_mem_mb;
    uint8_t brightness_pct;
    char model_name[48];
};

bool probe_and_init();
const DisplayState& state();
bool set_brightness(uint8_t percent);
bool flip_primary_surface(uint64_t phys_addr);
uint32_t read_pipe_scanline();
void show_status();

} // namespace trist::drivers::intel_uhd
