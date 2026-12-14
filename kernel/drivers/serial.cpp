// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "serial.hpp"

namespace trist::drivers::serial {
namespace {

uint16_t g_port = kCom1;
bool g_ready = false;

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline uint8_t inb(uint16_t port) {
    uint8_t val;
    asm volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

} // namespace

bool init(uint16_t port) {
    g_port = port;
    outb(static_cast<uint16_t>(port + 1), 0x00); // Disable interrupts
    outb(static_cast<uint16_t>(port + 3), 0x80); // Enable DLAB
    outb(static_cast<uint16_t>(port + 0), 0x03); // 38400 baud
    outb(static_cast<uint16_t>(port + 1), 0x00);
    outb(static_cast<uint16_t>(port + 3), 0x03); // 8N1
    outb(static_cast<uint16_t>(port + 2), 0xC7); // Enable FIFO
    outb(static_cast<uint16_t>(port + 4), 0x0B); // IRQs enabled, RTS/DSR set

    // Loopback test to verify UART exists
    outb(static_cast<uint16_t>(port + 4), 0x1E);
    outb(static_cast<uint16_t>(port + 0), 0xAE);
    const bool ok = (inb(static_cast<uint16_t>(port + 0)) == 0xAE);
    outb(static_cast<uint16_t>(port + 4), 0x0F);

    g_ready = ok;
    return ok;
}

bool is_ready() {
    return g_ready;
}

void write_char(char c) {
    if (!g_ready) return;
    if (c == '\n') {
        write_char('\r');
    }
    for (uint32_t spin = 0; spin < 100000; ++spin) {
        if ((inb(static_cast<uint16_t>(g_port + 5)) & 0x20u) != 0) {
            break;
        }
    }
    outb(g_port, static_cast<uint8_t>(c));
}

void write(const char* s) {
    if (!g_ready || !s) return;
    for (uint32_t i = 0; s[i] != '\0'; ++i) {
        write_char(s[i]);
    }
}

bool try_read_char(char& out_c) {
    if (!g_ready) return false;
    if ((inb(static_cast<uint16_t>(g_port + 5)) & 0x01u) == 0) {
        return false;
    }
    char c = static_cast<char>(inb(g_port));
    if (c == '\r') c = '\n';
    out_c = c;
    return true;
}

} // namespace trist::drivers::serial
