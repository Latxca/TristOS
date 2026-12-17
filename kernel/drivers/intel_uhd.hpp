// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::intel_uhd {

struct DisplayState {
    bool present;
    bool pipe_a_active;
    bool hdmi_connected;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint32_t panel_width;
    uint32_t panel_height;
    uint32_t stolen_mem_mb;
    uint8_t brightness_pct;
};

bool probe_and_init();
const DisplayState& state();
bool set_brightness(uint8_t percent);
bool flip_primary_surface(uint64_t phys_addr);
uint32_t read_pipe_scanline();
void show_status();

} // namespace trist::drivers::intel_uhd
