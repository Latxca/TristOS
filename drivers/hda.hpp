// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::hda {

struct HdaStatus {
    bool present;
    bool controller_ready;
    bool pcm_dma_ready;
    bool capture_dma_ready;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint16_t codec_mask;
    uint32_t primary_codec_id;
    uint8_t iss_count;
    uint8_t oss_count;
    bool mic_muted;
    bool speaker_muted;
    uint8_t master_volume_pct;
    bool hdmi_audio_present;
    char controller_name[48];
    char codec_name[48];
};

bool probe_and_init();
const HdaStatus& status();
bool play_pcm_tone(uint16_t frequency, uint16_t milliseconds);
bool play_pcm_buffer(const int16_t* stereo_pcm, size_t frames);
size_t capture_pcm_samples(int16_t* out_samples, size_t max_samples);
void set_mic_muted(bool muted);
void set_speaker_muted(bool muted);
void set_volume(uint8_t percent);
void show_status();

} // namespace trist::drivers::hda
