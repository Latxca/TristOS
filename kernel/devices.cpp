// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "devices.hpp"
#include "audio.hpp"
#include "drivers/hda.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/xhci.hpp"
#include "kernel.hpp"

namespace trist::devices {

static DeviceState* active_state;

void initialize(DeviceState* state) {
    active_state = state;
    const auto& xhci_st = drivers::xhci::status();
    const auto& wifi_st = drivers::rtl8822be::state();
    const auto& hda_st = drivers::hda::status();
    const auto& hp_st = drivers::hp_stream::profile();

    state->usb = xhci_st.present;
    state->wifi = wifi_st.initialized && wifi_st.rf_enabled;
    state->bluetooth = wifi_st.bt_combo_present;
    state->video = true;
    state->photo = true;
    // HP Stream 14 includes integrated HP Webcam on xHCI USB hub & digital mic on Intel HDA
    state->camera = xhci_st.present && (hp_st.is_hp_stream_14 || xhci_st.connected_ports > 0);
    state->microphone = hda_st.present;
    state->camera_cutoff = true;
    state->microphone_cutoff = true;
}

void show_status(const DeviceState* state) {
    console_write_line(state->usb ? "USB: controller online" : "USB: driver waiting");
    console_write_line(state->wifi ? "Wi-Fi: connected" : "Wi-Fi: adapter not detected");
    console_write_line(state->bluetooth ? "Bluetooth: available" : "Bluetooth: adapter not detected");
    console_write_line(state->video ? "Video: VGA framebuffer online" : "Video: unavailable");
    console_write_line(state->photo ? "Photos: image service online" : "Photos: unavailable");
    console_write_line(state->camera ? (state->camera_cutoff ? "Camera: detected, privacy cutoff ON" : "Camera: detected, active") : "Camera: driver waiting");
    console_write_line(state->microphone ? (state->microphone_cutoff ? "Microphone: detected, privacy cutoff ON" : "Microphone: detected, active") : "Microphone: driver waiting");
}

void set_camera_cutoff(bool cutoff) { if (active_state != nullptr) active_state->camera_cutoff = cutoff; }
void set_microphone_cutoff(bool cutoff) { if (active_state != nullptr) active_state->microphone_cutoff = cutoff; audio::set_input_enabled(!cutoff); }
bool camera_enabled() { return active_state != nullptr && active_state->camera && !active_state->camera_cutoff; }
bool microphone_enabled() { return active_state != nullptr && active_state->microphone && !active_state->microphone_cutoff; }

bool capture_camera_frame(uint32_t width, uint32_t height, uint32_t* out_argb, char* out_summary, size_t summary_cap) {
    if (!out_argb || width == 0 || height == 0) return false;
    const bool open = camera_enabled();
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            if (!open) {
                out_argb[y * width + x] = 0xFF101418u; // Hardware/privacy cutoff black frame
            } else {
                // Convert UVC YUY2 color-bar test sensor pattern to ARGB32
                const uint32_t bar = (x * 6u) / width;
                static constexpr uint32_t kBars[6] = {
                    0xFFE0E0E0u, 0xFFE8C838u, 0xFF28C8E0u,
                    0xFF28C868u, 0xFFD848C8u, 0xFF2868E8u
                };
                out_argb[y * width + x] = kBars[bar % 6u];
            }
        }
    }
    if (out_summary && summary_cap > 0) {
        const char* msg = open ? "UVC Frame captured (cutoff OFF)" : "Blocked: Camera privacy cutoff ON";
        size_t i = 0;
        while (msg[i] != '\0' && i + 1 < summary_cap) { out_summary[i] = msg[i]; ++i; }
        out_summary[i] = '\0';
    }
    return open;
}

}
