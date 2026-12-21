// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers {

struct MouseState {
    int32_t x;
    int32_t y;
    int32_t max_w;
    int32_t max_h;
    bool left_down;
    bool right_down;
    bool middle_down;
    bool left_clicked;
    bool right_clicked;
    bool ps2_present;
    bool usb_hid_active;
};

class Mouse {
public:
    void init(int32_t screen_w = 1366, int32_t screen_h = 768);
    void set_bounds(int32_t screen_w, int32_t screen_h);
    void feed_ps2_byte(uint8_t byte);
    void feed_hid_packet(uint8_t buttons, int8_t dx, int8_t dy);
    void poll();

    const MouseState& state() const { return state_; }
    bool consume_left_click();
    bool consume_right_click();

private:
    MouseState state_{};
    uint8_t packet_[3]{};
    uint8_t cycle_ = 0;
    bool prev_left_ = false;
    bool prev_right_ = false;
};

Mouse& mouse();

} // namespace trist::drivers
