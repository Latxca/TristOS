// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/mic.hpp"
#include "devices.hpp"
#include "drivers/hda.hpp"
#include "drivers/xhci.hpp"
#include "kernel.hpp"

namespace trist::drivers::mic {
namespace {

MicStatus g_status{};

void copy_text(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

} // namespace

bool probe_and_init() {
    g_status = MicStatus{};
    g_status.muted = devices::microphone_cutoff_enabled();
    g_status.sample_rate_hz = 48000u;
    g_status.channels = 2u;

    const auto& hs = hda::status();
    if (hs.present) {
        g_status.present = true;
        g_status.is_hda_dmic = true;
        copy_text(g_status.backend_name, sizeof(g_status.backend_name),
                  hs.capture_dma_ready ? "Intel HDA ADC/DMIC DMA" : "Generic PCI Audio Input");
        copy_text(g_status.model_name, sizeof(g_status.model_name),
                  hs.codec_name[0] ? hs.codec_name : "HDA Digital Microphone Array");
        return true;
    }

    for (size_t i = 0; i < xhci::device_count(); ++i) {
        const auto* udev = xhci::get_device(i);
        if (udev && udev->present && udev->usb_class == 0x01u) {
            g_status.present = true;
            g_status.is_generic_uac = true;
            copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic USB Audio Class (UAC)");
            copy_text(g_status.model_name, sizeof(g_status.model_name), "Generic USB Microphone");
            return true;
        }
    }

    copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic Virtual Mic Fallback");
    copy_text(g_status.model_name, sizeof(g_status.model_name), "No capture device attached");
    return false;
}

void set_mute(bool muted) {
    g_status.muted = muted;
    devices::set_microphone_cutoff(muted);
    hda::set_mic_muted(muted);
}

size_t capture_samples(int16_t* out_pcm, size_t max_samples) {
    g_status.muted = devices::microphone_cutoff_enabled();
    if (!out_pcm || max_samples == 0 || !g_status.present || g_status.muted) {
        g_status.last_peak_pct = 0;
        return 0;
    }

    size_t got = 0;
    if (g_status.is_hda_dmic && hda::status().capture_dma_ready) {
        got = hda::capture_pcm_samples(out_pcm, max_samples);
    }
    if (got == 0) {
        // Generic PCM frame zero-floor fallback when UAC/DMIC stream runs in polling mode
        const size_t n = (max_samples < 512u) ? max_samples : 512u;
        for (size_t i = 0; i < n; ++i) out_pcm[i] = 0;
        got = n;
    }

    int32_t peak = 0;
    for (size_t i = 0; i < got; ++i) {
        const int32_t v = (out_pcm[i] < 0) ? -static_cast<int32_t>(out_pcm[i]) : static_cast<int32_t>(out_pcm[i]);
        if (v > peak) peak = v;
    }
    g_status.last_peak_pct = static_cast<uint8_t>((peak * 100) / 32767);
    g_status.samples_captured += got;
    return got;
}

const MicStatus& status() {
    g_status.muted = devices::microphone_cutoff_enabled();
    return g_status;
}

void show_status() {
    g_status.muted = devices::microphone_cutoff_enabled();
    console_write("Microphone: ");
    if (!g_status.present) {
        console_write_line("not detected (generic fallback ready)");
        return;
    }
    console_write(g_status.model_name);
    console_write("  [");
    console_write(g_status.backend_name);
    console_write("]  ");
    console_write_dec(g_status.sample_rate_hz);
    console_write("Hz  cutoff=");
    console_write(g_status.muted ? "MUTED" : "LIVE");
    console_write("  peak=");
    console_write_dec(g_status.last_peak_pct);
    console_write_line("%");
}

} // namespace trist::drivers::mic
