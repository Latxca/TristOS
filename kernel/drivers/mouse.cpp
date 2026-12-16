// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/mouse.hpp"

namespace trist::drivers {
namespace {

inline uint8_t inb(uint16_t port) {
    uint8_t v;
    asm volatile("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
inline void outb(uint16_t port, uint8_t v) {
    asm volatile("outb %0, %1" : : "a"(v), "Nd"(port));
}

bool wait_input_clear() {
    for (uint32_t i = 0; i < 100000u; ++i) {
        if ((inb(0x64u) & 0x02u) == 0) return true;
        asm volatile("pause");
    }
    return false;
}

bool wait_output_full() {
    for (uint32_t i = 0; i < 100000u; ++i) {
        if ((inb(0x64u) & 0x01u) != 0) return true;
        asm volatile("pause");
    }
    return false;
}

void write_mouse(uint8_t cmd) {
    if (!wait_input_clear()) return;
    outb(0x64u, 0xD4u);
    if (!wait_input_clear()) return;
    outb(0x60u, cmd);
}

} // namespace

Mouse& mouse() {
    static Mouse inst;
    return inst;
}

void Mouse::init(int32_t screen_w, int32_t screen_h) {
    state_ = MouseState{};
    state_.max_w = (screen_w > 0) ? screen_w : 1366;
    state_.max_h = (screen_h > 0) ? screen_h : 768;
    state_.x = state_.max_w / 2;
    state_.y = state_.max_h / 2;
    cycle_ = 0;
    prev_left_ = false;
    prev_right_ = false;

    // Enable PS/2 Auxiliary Device on 8042 controller if present
    if (!wait_input_clear()) return;
    outb(0x64u, 0xA8u); // Enable aux port
    if (!wait_input_clear()) return;
    outb(0x64u, 0x20u); // Read Compaq status byte
    if (wait_output_full()) {
        uint8_t status = inb(0x60u);
        status |= 0x02u;  // Enable IRQ12
        status &= ~0x20u; // Enable mouse clock
        if (wait_input_clear()) {
            outb(0x64u, 0x60u);
            if (wait_input_clear()) outb(0x60u, status);
        }
    }

    write_mouse(0xF6u); // Set defaults
    if (wait_output_full()) (void)inb(0x60u);
    write_mouse(0xF4u); // Enable data reporting
    if (wait_output_full() && inb(0x60u) == 0xFAu) {
        state_.ps2_present = true;
    }
}

void Mouse::set_bounds(int32_t screen_w, int32_t screen_h) {
    if (screen_w > 0) state_.max_w = screen_w;
    if (screen_h > 0) state_.max_h = screen_h;
    if (state_.x >= state_.max_w) state_.x = state_.max_w - 1;
    if (state_.y >= state_.max_h) state_.y = state_.max_h - 1;
}

void Mouse::feed_ps2_byte(uint8_t byte) {
    if (cycle_ == 0 && (byte & 0x08u) == 0) {
        return; // Re-sync standard 3-byte PS/2 mouse packet (bit 3 always 1)
    }
    packet_[cycle_++] = byte;
    if (cycle_ < 3) return;
    cycle_ = 0;

    const uint8_t flags = packet_[0];
    if ((flags & 0xC0u) != 0) return; // Discard X/Y overflow

    const int8_t dx = static_cast<int8_t>(packet_[1]);
    const int8_t dy = static_cast<int8_t>(packet_[2]);
    // PS/2 Y is upward; screen Y is downward
    feed_hid_packet(static_cast<uint8_t>(flags & 0x07u), dx, static_cast<int8_t>(-dy));
}

void Mouse::feed_hid_packet(uint8_t buttons, int8_t dx, int8_t dy) {
    state_.x += static_cast<int32_t>(dx);
    state_.y += static_cast<int32_t>(dy);
    if (state_.x < 0) state_.x = 0;
    if (state_.y < 0) state_.y = 0;
    if (state_.x >= state_.max_w) state_.x = state_.max_w - 1;
    if (state_.y >= state_.max_h) state_.y = state_.max_h - 1;

    const bool l = (buttons & 0x01u) != 0;
    const bool r = (buttons & 0x02u) != 0;
    const bool m = (buttons & 0x04u) != 0;

    if (l && !prev_left_) state_.left_clicked = true;
    if (r && !prev_right_) state_.right_clicked = true;
    prev_left_ = l;
    prev_right_ = r;

    state_.left_down = l;
    state_.right_down = r;
    state_.middle_down = m;
}

void Mouse::poll() {
    while ((inb(0x64u) & 0x21u) == 0x21u) {
        feed_ps2_byte(inb(0x60u));
    }
}

bool Mouse::consume_left_click() {
    if (!state_.left_clicked) return false;
    state_.left_clicked = false;
    return true;
}

bool Mouse::consume_right_click() {
    if (!state_.right_clicked) return false;
    state_.right_clicked = false;
    return true;
}

} // namespace trist::drivers
