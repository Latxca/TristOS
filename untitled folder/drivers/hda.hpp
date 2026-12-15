// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::hda {

struct HdaStatus {
    bool present;
    bool controller_ready;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint16_t codec_mask;
    uint32_t primary_codec_id;
    bool mic_muted;
    bool speaker_muted;
    uint8_t master_volume_pct;
};

bool probe_and_init();
const HdaStatus& status();
void set_mic_muted(bool muted);
void set_speaker_muted(bool muted);
void set_volume(uint8_t percent);
void show_status();

} // namespace trist::drivers::hda
