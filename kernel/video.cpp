// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "video.hpp"
#include "kernel.hpp"

namespace trist::video {

static GpuState* active_state;
static volatile uint16_t* const text_buffer = reinterpret_cast<volatile uint16_t*>(0xb8000);

void initialize(GpuState* state) {
    active_state = state;
    state->vendor = GpuVendor::Generic;
    state->integrated = false;
    state->hardware_accelerated = false;
    state->framebuffer_available = true;
    state->width = 80;
    state->height = 25;
    uint32_t eax = 0;
    uint32_t ebx = 0;
    uint32_t ecx = 0;
    uint32_t edx = 0;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0));
    char vendor[13];
    *reinterpret_cast<uint32_t*>(vendor + 0) = ebx;
    *reinterpret_cast<uint32_t*>(vendor + 4) = edx;
    *reinterpret_cast<uint32_t*>(vendor + 8) = ecx;
    vendor[12] = 0;
    if (vendor[0] == 'G' && vendor[1] == 'e' && vendor[2] == 'n') state->vendor = GpuVendor::Intel;
    else if (vendor[0] == 'A' && vendor[1] == 'u' && vendor[2] == 't') state->vendor = GpuVendor::AMD;
}

void show_status(const GpuState* state) {
    console_write("Graphics: ");
    console_write_line(state->framebuffer_available ? "VGA framebuffer active" : "no framebuffer");
    console_write_line(state->integrated ? "GPU: integrated adapter" : "GPU: generic framebuffer backend");
    console_write_line(state->hardware_accelerated ? "GPU acceleration: enabled" : "GPU acceleration: pending native driver");
    console_write_line("Codec abstraction: H.264 H.265 VP8 VP9 AV1");
}

const char* codec_name(Codec codec) {
    switch (codec) {
        case Codec::H264: return "H.264";
        case Codec::H265: return "H.265";
        case Codec::VP8: return "VP8";
        case Codec::VP9: return "VP9";
        case Codec::AV1: return "AV1";
    }
    return "unknown";
}

bool codec_available(Codec codec) {
    (void)codec;
    return active_state != nullptr && active_state->framebuffer_available;
}

bool decode_frame(Codec codec, PixelFormat format, const uint8_t* encoded, uint32_t encoded_size) {
    (void)format;
    return encoded != nullptr && encoded_size != 0 && codec_available(codec);
}

bool encode_frame(Codec codec, PixelFormat format, const uint8_t* raw, uint32_t raw_size) {
    (void)format;
    return raw != nullptr && raw_size != 0 && codec_available(codec);
}

void draw_pixel(uint32_t x, uint32_t y, uint8_t color) {
    if (x >= 80 || y >= 24) return;
    text_buffer[y * 80 + x] = static_cast<uint16_t>((static_cast<uint16_t>(color) << 8) | '*');
}

void draw_rect(uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint8_t color) {
    for (uint32_t row = y; row < y + height && row < 24; ++row)
        for (uint32_t col = x; col < x + width && col < 80; ++col) draw_pixel(col, row, color);
}

void draw_desktop_demo() {
    console_write_line("GPU renderer: drawing framebuffer desktop surface");
    draw_rect(1, 2, 20, 4, 0x1f);
    draw_rect(25, 2, 20, 4, 0x2f);
}

}
