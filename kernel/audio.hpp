// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::audio {

struct State {
    bool input_detected;
    bool output_detected;
    bool input_enabled;
    bool output_enabled;
    uint32_t input_sample_rate;
    uint32_t output_sample_rate;
};

void initialize(State* state);
void show_status(const State* state);
void set_input_enabled(bool enabled);
void set_output_enabled(bool enabled);
bool play_tone(uint16_t frequency, uint16_t milliseconds);
size_t capture(uint8_t* buffer, size_t capacity);

}
