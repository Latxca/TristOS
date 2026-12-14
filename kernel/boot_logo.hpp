// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::bootlogo {

struct BgrtStatus {
    bool acpi_found;
    bool oem_bgrt_present;
    bool using_tristosbootimg;
    uint64_t bmp_addr;
    uint32_t bmp_width;
    uint32_t bmp_height;
    uint32_t offset_x;
    uint32_t offset_y;
};

// Probes ACPI BGRT (motherboard OEM boot logo); if absent or invalid, uses
// tristosbootimg above the loading circle.
void init_and_show(uint64_t boot_info_ptr);

// Advances the animated loading circle directly below the boot image.
void advance_spinner(const char* status_label);

// Returns detected BGRT / fallback status.
const BgrtStatus& status();

} // namespace trist::bootlogo
