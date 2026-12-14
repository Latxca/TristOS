// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/keyboard.hpp"

namespace trist::drivers {

namespace {

inline uint8_t inb(uint16_t port) {
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

inline void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

inline void cpu_pause() {
    asm volatile("pause");
}

// US QWERTY Scan Code Set 1 (unshifted)
constexpr char SCANCODE_SET1_NORMAL[128] = {
    0,    27,  '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q',  'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,  'a',  's',
    'd',  'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,  '\\', 'z', 'x', 'c',  'v',
    'b',  'n', 'm', ',', '.', '/', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   '7', '8', '9', '-', '4', '5', '6', '+',  '1',
    '2',  '3', '0', '.', 0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0
};

// US QWERTY Scan Code Set 1 (shifted)
constexpr char SCANCODE_SET1_SHIFT[128] = {
    0,    27,  '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q',  'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,  'A',  'S',
    'D',  'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|', 'Z', 'X', 'C',  'V',
    'B',  'N', 'M', '<', '>', '?', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   '7', '8', '9', '-', '4', '5', '6', '+',  '1',
    '2',  '3', '0', '.', 0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,    0
};

constexpr uint8_t SC_LEFT_SHIFT_MAKE  = 0x2A;
constexpr uint8_t SC_LEFT_SHIFT_BREAK = 0xAA;
constexpr uint8_t SC_RIGHT_SHIFT_MAKE  = 0x36;
constexpr uint8_t SC_RIGHT_SHIFT_BREAK = 0xB6;
constexpr uint8_t SC_CTRL_MAKE         = 0x1D;
constexpr uint8_t SC_CTRL_BREAK        = 0x9D;
constexpr uint8_t SC_ALT_MAKE          = 0x38;
constexpr uint8_t SC_ALT_BREAK         = 0xB8;
constexpr uint8_t SC_DEL_MAKE          = 0x53;
constexpr uint8_t SC_CAPS_LOCK_MAKE    = 0x3A;
constexpr uint8_t SC_EXTENDED_PREFIX   = 0xE0;
constexpr uint8_t SC_BREAK_BIT         = 0x80;

} // namespace

Keyboard& keyboard() {
    static Keyboard instance;
    return instance;
}

void Keyboard::init() {
    head_ = 0;
    tail_ = 0;
    left_shift_ = false;
    right_shift_ = false;
    ctrl_down_ = false;
    alt_down_ = false;
    caps_lock_ = false;
    extended_scancode_ = false;
    cad_requested_ = false;

    while (inb(STATUS_PORT) & STATUS_OUTPUT_FULL) {
        (void)inb(DATA_PORT);
    }
    outb(STATUS_PORT, 0xAE);
}

void Keyboard::push_char(char c) {
    if (c == 0) {
        return;
    }
    size_t next_head = (head_ + 1) % BUFFER_SIZE;
    if (next_head != tail_) {
        buffer_[head_] = c;
        head_ = next_head;
    }
}

bool Keyboard::pop_char(char& out_char) {
    if (head_ == tail_) {
        return false;
    }
    out_char = buffer_[tail_];
    tail_ = (tail_ + 1) % BUFFER_SIZE;
    return true;
}

char Keyboard::translate_set1(uint8_t code, bool shifted) const {
    char base = SCANCODE_SET1_NORMAL[code];
    char upper = SCANCODE_SET1_SHIFT[code];

    if (base >= 'a' && base <= 'z') {
        bool uppercase = shifted ^ caps_lock_;
        return uppercase ? upper : base;
    }
    return shifted ? upper : base;
}

void Keyboard::handle_scancode(uint8_t scancode) {
    if (scancode == SC_EXTENDED_PREFIX) {
        extended_scancode_ = true;
        return;
    }

    if (extended_scancode_) {
        extended_scancode_ = false;
        if (scancode == SC_CTRL_MAKE) { ctrl_down_ = true; return; }
        if (scancode == SC_CTRL_BREAK) { ctrl_down_ = false; return; }
        if (scancode == SC_ALT_MAKE) { alt_down_ = true; return; }
        if (scancode == SC_ALT_BREAK) { alt_down_ = false; return; }
        if (scancode == SC_DEL_MAKE && ctrl_down_ && alt_down_) {
            cad_requested_ = true;
            return;
        }
        if (scancode == 0x48) { push_char(0x11); return; } // Up arrow
        if (scancode == 0x50) { push_char(0x12); return; } // Down arrow
        if (scancode == 0x4B) { push_char(0x13); return; } // Left arrow
        if (scancode == 0x4D) { push_char(0x14); return; } // Right arrow
        return;
    }

    if (scancode == 0x3B) { push_char(0x15); return; } // F1

    if (scancode == SC_CTRL_MAKE) { ctrl_down_ = true; return; }
    if (scancode == SC_CTRL_BREAK) { ctrl_down_ = false; return; }
    if (scancode == SC_ALT_MAKE) { alt_down_ = true; return; }
    if (scancode == SC_ALT_BREAK) { alt_down_ = false; return; }
    if (scancode == SC_LEFT_SHIFT_MAKE) { left_shift_ = true; return; }
    if (scancode == SC_LEFT_SHIFT_BREAK) { left_shift_ = false; return; }
    if (scancode == SC_RIGHT_SHIFT_MAKE) { right_shift_ = true; return; }
    if (scancode == SC_RIGHT_SHIFT_BREAK) { right_shift_ = false; return; }
    if (scancode == SC_CAPS_LOCK_MAKE) { caps_lock_ = !caps_lock_; return; }

    if (scancode == SC_DEL_MAKE && ctrl_down_ && alt_down_) {
        cad_requested_ = true;
        return;
    }

    if (scancode & SC_BREAK_BIT) {
        return;
    }

    char ch = translate_set1(scancode & 0x7F, shift_active());
    push_char(ch);
}

void Keyboard::feed_scancode(uint8_t scancode) {
    handle_scancode(scancode);
}

bool Keyboard::consume_cad_request() {
    if (!cad_requested_) {
        return false;
    }
    cad_requested_ = false;
    return true;
}

bool Keyboard::poll_char(char& out_char) {
    // Also drain controller if interrupts are disabled or before IRQ1 fires
    while (inb(STATUS_PORT) & STATUS_OUTPUT_FULL) {
        uint8_t scancode = inb(DATA_PORT);
        handle_scancode(scancode);
    }
    return pop_char(out_char);
}

char Keyboard::wait_char() {
    char ch = 0;
    while (!poll_char(ch)) {
        if (cad_requested_) {
            return 0;
        }
        cpu_pause();
    }
    return ch;
}

} // namespace trist::drivers
