// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::camera {

struct CameraStatus {
    bool present;
    bool is_generic_uvc;
    bool streaming;
    bool privacy_cutoff;
    uint16_t vendor_id;
    uint16_t product_id;
    uint32_t width;
    uint32_t height;
    uint64_t frames_captured;
    char backend_name[36];
    char model_name[48];
};

bool probe_and_init();
void set_cutoff(bool blocked);
bool start_stream();
void stop_stream();
bool capture_frame(uint32_t* out_bgra, size_t max_pixels, uint32_t* out_w, uint32_t* out_h);
const CameraStatus& status();
void show_status();

} // namespace trist::drivers::camera
