// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "devices.hpp"
#include "audio.hpp"
#include "kernel.hpp"

namespace trist::devices {

static DeviceState* active_state;

void initialize(DeviceState* state) {
    active_state = state;
    state->usb = false;
    state->wifi = false;
    state->bluetooth = false;
    state->video = true;
    state->photo = true;
    state->camera = false;
    state->microphone = false;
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

}
