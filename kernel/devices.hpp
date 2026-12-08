// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

namespace trist::devices {

struct DeviceState { bool usb; bool wifi; bool bluetooth; bool video; bool photo; bool camera; bool microphone; bool camera_cutoff; bool microphone_cutoff; };

void initialize(DeviceState* state);
void show_status(const DeviceState* state);
void set_camera_cutoff(bool cutoff);
void set_microphone_cutoff(bool cutoff);
bool camera_enabled();
bool microphone_enabled();

}
