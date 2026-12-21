// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::mic {

struct MicStatus {
    bool present;
    bool is_hda_dmic;
    bool is_generic_uac;
    bool muted;
    uint32_t sample_rate_hz;
    uint8_t channels;
    uint8_t last_peak_pct;
    uint64_t samples_captured;
    char backend_name[36];
    char model_name[48];
};

bool probe_and_init();
void set_mute(bool muted);
size_t capture_samples(int16_t* out_pcm, size_t max_samples);
const MicStatus& status();
void show_status();

} // namespace trist::drivers::mic
