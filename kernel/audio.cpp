// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "audio.hpp"
#include "kernel.hpp"

namespace trist::audio {

static State* active_state;

void initialize(State* state) {
    active_state = state;
    state->input_detected = false;
    state->output_detected = false;
    state->input_enabled = false;
    state->output_enabled = false;
    state->input_sample_rate = 48000;
    state->output_sample_rate = 48000;
}

void show_status(const State* state) {
    console_write_line(state->input_detected ? (state->input_enabled ? "Audio input: active" : "Audio input: muted") : "Audio input: driver waiting");
    console_write_line(state->output_detected ? (state->output_enabled ? "Audio output: active" : "Audio output: muted") : "Audio output: driver waiting");
}

void set_input_enabled(bool enabled) {
    if (active_state != nullptr) active_state->input_enabled = enabled && active_state->input_detected;
}

void set_output_enabled(bool enabled) {
    if (active_state != nullptr) active_state->output_enabled = enabled && active_state->output_detected;
}

bool play_tone(uint16_t frequency, uint16_t milliseconds) {
    (void)frequency;
    (void)milliseconds;
    return active_state != nullptr && active_state->output_detected && active_state->output_enabled;
}

size_t capture(uint8_t* buffer, size_t capacity) {
    if (buffer == nullptr || active_state == nullptr || !active_state->input_detected || !active_state->input_enabled) return 0;
    for (size_t i = 0; i < capacity; ++i) buffer[i] = 0;
    return capacity;
}

}
