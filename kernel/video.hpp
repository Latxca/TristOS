// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "codecs.hpp"
#include <stdint.h>

namespace trist::video {

enum class Codec : uint8_t { H264 = 0, H265 = 1, VP8 = 2, VP9 = 3, AV1 = 4 };
enum class PixelFormat : uint8_t { I420, NV12 };

enum class GpuVendor : uint8_t { Generic, Intel, AMD, Unknown };

struct GpuState {
    GpuVendor vendor;
    bool integrated;
    bool hardware_accelerated;
    bool framebuffer_available;
    uint32_t width;
    uint32_t height;
};

void initialize(GpuState* state);
void show_status(const GpuState* state);
const char* codec_name(Codec codec);
bool codec_available(Codec codec);
bool inspect_bitstream(Codec codec, const uint8_t* encoded, uint32_t encoded_size, TristNaluInfo* out_info);
bool decode_frame(Codec codec, PixelFormat format, const uint8_t* encoded, uint32_t encoded_size);
bool encode_frame(Codec codec, PixelFormat format, const uint8_t* raw, uint32_t raw_size);
void draw_pixel(uint32_t x, uint32_t y, uint8_t color);
void draw_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint8_t color);
void draw_desktop_demo();
void run_codec_self_test();

} // namespace trist::video
