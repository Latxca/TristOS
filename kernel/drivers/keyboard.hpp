// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstdint>
#include <cstddef>

namespace trist::drivers {

class Keyboard {
public:
    void init();
    void feed_scancode(uint8_t scancode);
    bool poll_char(char& out_char);
    char wait_char();

    bool shift_active() const { return left_shift_ || right_shift_; }
    bool ctrl_active() const { return ctrl_down_; }
    bool alt_active() const { return alt_down_; }
    bool caps_lock_active() const { return caps_lock_; }
    bool consume_cad_request();

private:
    static constexpr uint16_t DATA_PORT = 0x60;
    static constexpr uint16_t STATUS_PORT = 0x64;
    static constexpr uint8_t STATUS_OUTPUT_FULL = 0x01;

    static constexpr size_t BUFFER_SIZE = 256;

    bool left_shift_ = false;
    bool right_shift_ = false;
    bool ctrl_down_ = false;
    bool alt_down_ = false;
    bool caps_lock_ = false;
    bool extended_scancode_ = false;
    volatile bool cad_requested_ = false;

    char buffer_[BUFFER_SIZE]{};
    volatile size_t head_ = 0;
    volatile size_t tail_ = 0;

    void push_char(char c);
    bool pop_char(char& out_char);
    void handle_scancode(uint8_t scancode);
    char translate_set1(uint8_t code, bool shifted) const;
};

Keyboard& keyboard();

} // namespace trist::drivers
