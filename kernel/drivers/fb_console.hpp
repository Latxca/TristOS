// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::fb_console {

void init(uint64_t boot_info_ptr);
bool is_active();

uint32_t width_px();
uint32_t height_px();
uint32_t cols();
uint32_t rows();

void clear(uint8_t vga_attr);
void put_cell(uint32_t col, uint32_t row, char ch, uint8_t vga_attr);
void scroll_up(uint32_t top_rows, uint8_t vga_attr);

} // namespace trist::drivers::fb_console
