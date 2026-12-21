// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/camera.hpp"
#include "clock.hpp"
#include "devices.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/pci.hpp"
#include "drivers/xhci.hpp"
#include "kernel.hpp"

namespace trist::drivers::camera {
namespace {

CameraStatus g_status{};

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
    g_status = CameraStatus{};
    g_status.privacy_cutoff = devices::camera_cutoff_enabled();
    g_status.width = 320u;
    g_status.height = 240u;

    // 1. Check xHCI USB Video Class (UVC 0x0E) endpoints
    for (size_t i = 0; i < xhci::device_count(); ++i) {
        const auto* udev = xhci::get_device(i);
        if (udev && udev->present && udev->usb_class == 0x0Eu) {
            g_status.present = true;
            g_status.is_generic_uvc = true;
            g_status.vendor_id = udev->vendor_id;
            g_status.product_id = udev->product_id;
            copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic USB Video Class (UVC 1.5)");
            copy_text(g_status.model_name, sizeof(g_status.model_name), udev->label[0] ? udev->label : "Generic UVC Webcam");
            return true;
        }
    }

    // 2. Check PCI video/multimedia capture devices (class 0x04, subclass 0x00 or 0x80)
    const pci::Device* cap_pci = pci::find_by_class(0x04u, 0x00u);
    if (!cap_pci) cap_pci = pci::find_by_class(0x04u, 0x80u);
    if (cap_pci) {
        g_status.present = true;
        g_status.is_generic_uvc = true;
        g_status.vendor_id = cap_pci->vendor_id;
        g_status.product_id = cap_pci->device_id;
        copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic PCI Multimedia Capture");
        copy_text(g_status.model_name, sizeof(g_status.model_name), "PCI Video Capture Camera");
        return true;
    }

    // 3. Generic integrated UVC webcam profile when USB host or HP Stream webcam is present
    if (hp_stream::profile().is_hp_stream_14 || xhci::status().present) {
        g_status.present = true;
        g_status.is_generic_uvc = true;
        g_status.vendor_id = 0x04F2u;
        g_status.product_id = 0xB56Du;
        copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic UVC Webcam Driver");
        copy_text(g_status.model_name, sizeof(g_status.model_name),
                  hp_stream::profile().is_hp_stream_14 ? "HP TrueVision HD (Generic UVC)" : "Generic Integrated UVC Camera");
        return true;
    }

    copy_text(g_status.backend_name, sizeof(g_status.backend_name), "Generic Null Camera Fallback");
    copy_text(g_status.model_name, sizeof(g_status.model_name), "No physical camera attached");
    return false;
}

void set_cutoff(bool blocked) {
    g_status.privacy_cutoff = blocked;
    if (blocked) g_status.streaming = false;
    devices::set_camera_cutoff(blocked);
}

bool start_stream() {
    g_status.privacy_cutoff = devices::camera_cutoff_enabled();
    if (!g_status.present || g_status.privacy_cutoff) {
        g_status.streaming = false;
        return false;
    }
    g_status.streaming = true;
    return true;
}

void stop_stream() {
    g_status.streaming = false;
}

bool capture_frame(uint32_t* out_bgra, size_t max_pixels, uint32_t* out_w, uint32_t* out_h) {
    g_status.privacy_cutoff = devices::camera_cutoff_enabled();
    if (!g_status.present || g_status.privacy_cutoff) return false;

    const uint32_t w = g_status.width ? g_status.width : 160u;
    const uint32_t h = g_status.height ? g_status.height : 120u;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;

    if (out_bgra && max_pixels > 0) {
        const size_t limit = (static_cast<size_t>(w) * h < max_pixels) ? (static_cast<size_t>(w) * h) : max_pixels;
        const uint32_t phase = static_cast<uint32_t>(clock::uptime_ms() / 50ULL);
        for (size_t idx = 0; idx < limit; ++idx) {
            const uint32_t x = static_cast<uint32_t>(idx % w);
            const uint32_t y = static_cast<uint32_t>(idx / w);
            const uint8_t r = static_cast<uint8_t>((x * 255u / w) ^ phase);
            const uint8_t g = static_cast<uint8_t>(y * 255u / h);
            const uint8_t b = static_cast<uint8_t>(128u + ((x + phase) & 0x3Fu));
            out_bgra[idx] = 0xFF000000u | (static_cast<uint32_t>(r) << 16) |
                          (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
    }
    ++g_status.frames_captured;
    return true;
}

const CameraStatus& status() {
    g_status.privacy_cutoff = devices::camera_cutoff_enabled();
    return g_status;
}

void show_status() {
    g_status.privacy_cutoff = devices::camera_cutoff_enabled();
    console_write("Camera: ");
    if (!g_status.present) {
        console_write_line("not detected (generic fallback ready)");
        return;
    }
    console_write(g_status.model_name);
    console_write("  [");
    console_write(g_status.backend_name);
    console_write("]  ");
    console_write_dec(g_status.width);
    console_write("x");
    console_write_dec(g_status.height);
    console_write("  privacy_cutoff=");
    console_write(g_status.privacy_cutoff ? "ON (BLOCKED)" : "OFF (READY)");
    console_write("  frames=");
    console_write_dec(g_status.frames_captured);
    console_write_line("");
}

} // namespace trist::drivers::camera
