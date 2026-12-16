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

// Full-resolution pixel drawing primitives & double-buffered compositor API
void begin_frame();
void present();
void put_pixel_px(int32_t x, int32_t y, uint32_t rgb);
void fill_rect_px(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb);
void draw_rect_outline_px(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb);
void draw_text_px(int32_t x, int32_t y, const char* s, uint32_t fg_rgb, uint32_t bg_rgb, bool transparent_bg = false);
void blit_argb_px(int32_t x, int32_t y, uint32_t w, uint32_t h, const uint32_t* argb);

} // namespace trist::drivers::fb_console
