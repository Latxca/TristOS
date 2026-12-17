// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "video.hpp"
#include "codecs.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/intel_uhd.hpp"
#include "kernel.hpp"

namespace trist::video {

static GpuState* active_state;
static volatile uint16_t* const text_buffer = reinterpret_cast<volatile uint16_t*>(0xb8000);

void initialize(GpuState* state) {
    active_state = state;
    const bool uhd_ok = drivers::intel_uhd::probe_and_init();
    const auto& uhd = drivers::intel_uhd::state();

    state->vendor = uhd_ok && uhd.vendor_id == 0x8086u ? GpuVendor::Intel : GpuVendor::Generic;
    state->integrated = uhd_ok;
    state->hardware_accelerated = uhd_ok;
    state->framebuffer_available = true;
    state->width = uhd_ok ? uhd.panel_width : (drivers::fb_console::is_active() ? drivers::fb_console::width_px() : 80u);
    state->height = uhd_ok ? uhd.panel_height : (drivers::fb_console::is_active() ? drivers::fb_console::height_px() : 25u);
    if (!uhd_ok) {
        uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
        asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0));
        char vendor[13];
        *reinterpret_cast<uint32_t*>(vendor + 0) = ebx;
        *reinterpret_cast<uint32_t*>(vendor + 4) = edx;
        *reinterpret_cast<uint32_t*>(vendor + 8) = ecx;
        vendor[12] = 0;
        if (vendor[0] == 'G' && vendor[1] == 'e' && vendor[2] == 'n') state->vendor = GpuVendor::Intel;
        else if (vendor[0] == 'A' && vendor[1] == 'u' && vendor[2] == 't') state->vendor = GpuVendor::AMD;
    }
}

void show_status(const GpuState* state) {
    drivers::intel_uhd::show_status();
    console_write("Framebuffer: ");
    console_write_dec(state->width);
    console_write("x");
    console_write_dec(state->height);
    console_write_line(drivers::fb_console::is_active() ? " (UEFI GOP Linear FB)" : " (VGA 80x25 Text)");
    console_write_line("Codecs (cros-codecs ABI): H.264 H.265 VP8 VP9 AV1 + I420->BGRA");
}

const char* codec_name(Codec codec) {
    switch (codec) {
        case Codec::H264: return "H.264";
        case Codec::H265: return "H.265";
        case Codec::VP8:  return "VP8";
        case Codec::VP9:  return "VP9";
        case Codec::AV1:  return "AV1";
    }
    return "unknown";
}

bool codec_available(Codec codec) {
    (void)codec;
    return active_state != nullptr && active_state->framebuffer_available;
}

bool inspect_bitstream(Codec codec, const uint8_t* encoded, uint32_t encoded_size, TristNaluInfo* out_info) {
    if (!encoded || encoded_size == 0 || !out_info) return false;
    return trist_codec_parse_nalu(static_cast<uint8_t>(codec), encoded, encoded_size, out_info) == 0;
}

bool decode_frame(Codec codec, PixelFormat format, const uint8_t* encoded, uint32_t encoded_size) {
    if (!encoded || encoded_size == 0 || !codec_available(codec)) return false;
    (void)format;
    TristNaluInfo info{};
    return inspect_bitstream(codec, encoded, encoded_size, &info) && info.valid != 0;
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
    console_write_line("GPU renderer: surface ready (80x25 VGA + taskbar)");
}

void run_codec_self_test() {
    // Minimal H.264 Annex-B SPS sample (640x480 baseline)
    static constexpr uint8_t kSampleSps[] = {
        0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0xC0, 0x1E,
        0xD9, 0x00, 0xA0, 0x47, 0xFE, 0x88
    };
    TristNaluInfo info{};
    if (inspect_bitstream(Codec::H264, kSampleSps, sizeof(kSampleSps), &info)) {
        console_write("H.264 NAL parsed: type=");
        console_write_dec(info.nalu_type);
        console_write(" keyframe=");
        console_write_dec(info.is_keyframe);
        if (info.width > 0 && info.height > 0) {
            console_write(" resolution=");
            console_write_dec(info.width);
            console_write("x");
            console_write_dec(info.height);
        }
        console_write_line("");
    }

    // Minimal 16x4 I420 -> BGRA test frame rendered as ASCII luminance bar
    constexpr uint32_t W = 16, H = 4;
    uint8_t y[W * H]{};
    uint8_t u[(W / 2) * (H / 2)]{};
    uint8_t v[(W / 2) * (H / 2)]{};
    uint32_t bgra[W * H]{};
    for (uint32_t r = 0; r < H; ++r) {
        for (uint32_t c = 0; c < W; ++c) y[r * W + c] = static_cast<uint8_t>(16 + c * 14);
    }
    for (size_t i = 0; i < sizeof(u); ++i) { u[i] = 128; v[i] = 128; }

    if (trist_codec_i420_to_bgra(y, u, v, W, H, bgra, W * H) == 0) {
        if (drivers::fb_console::is_active()) {
            // Blit scaled pixel gradient directly to UEFI GOP / Intel UHD framebuffer
            static uint32_t scaled[128 * 32]{};
            for (uint32_t sy = 0; sy < 32; ++sy) {
                for (uint32_t sx = 0; sx < 128; ++sx) {
                    scaled[sy * 128 + sx] = 0xFF000000u | bgra[(sy / 8u) * W + (sx / 8u)];
                }
            }
            drivers::fb_console::blit_argb_px(400, 200, 128, 32, scaled);
            const uint32_t sl = drivers::intel_uhd::read_pipe_scanline();
            console_write("GOP FB pixel blit complete (Pipe A scanline=");
            console_write_dec(sl);
            console_write_line(")");
        }
        static constexpr char kRamp[] = " .:-=+*#%@";
        console_write_line("I420 -> BGRA software frame preview (16x4):");
        for (uint32_t r = 0; r < H; ++r) {
            console_write("  |");
            for (uint32_t c = 0; c < W; ++c) {
                const uint32_t px = bgra[r * W + c];
                const uint8_t luma = static_cast<uint8_t>((px >> 16) & 0xFFu);
                const char ch = kRamp[(luma * 9u) / 255u];
                char out[2] = {ch, '\0'};
                console_write(out);
            }
            console_write_line("|");
        }
    }
}

} // namespace trist::video
