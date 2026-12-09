// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "telephony.hpp"
#include "kernel.hpp"

namespace trist::telephony {

static uint8_t inb(uint16_t port) {
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static bool serial_present(uint16_t port) {
    outb(static_cast<uint16_t>(port + 1), 0);
    outb(static_cast<uint16_t>(port + 3), 0x80);
    outb(static_cast<uint16_t>(port), 1);
    outb(static_cast<uint16_t>(port + 1), 0);
    outb(static_cast<uint16_t>(port + 3), 3);
    outb(static_cast<uint16_t>(port + 2), 0xc7);
    outb(static_cast<uint16_t>(port + 4), 0x0b);
    return (inb(static_cast<uint16_t>(port + 5)) & 0x20) != 0;
}

void initialize(State* state) {
    state->base_port = 0;
    state->modem_detected = false;
    state->line_connected = false;
    state->dialup_connected = false;
    if (serial_present(0x3f8)) { state->base_port = 0x3f8; state->modem_detected = true; }
    else if (serial_present(0x2f8)) { state->base_port = 0x2f8; state->modem_detected = true; }
}

void show_status(const State* state) {
    console_write("Telephone: ");
    console_write_line(state->modem_detected ? "serial modem detected" : "no serial modem detected");
    console_write_line(state->dialup_connected ? "Dial-up Internet: connected" : "Dial-up Internet: disconnected");
}

bool dial(State* state, const char* number) {
    if (state == nullptr || !state->modem_detected || number == nullptr) return false;
    const char* prefix = "ATDT";
    for (size_t i = 0; prefix[i] != 0; ++i) outb(state->base_port, static_cast<uint8_t>(prefix[i]));
    for (size_t i = 0; number[i] != 0; ++i) outb(state->base_port, static_cast<uint8_t>(number[i]));
    outb(state->base_port, '\r');
    state->line_connected = true;
    return true;
}

void hangup(State* state) {
    if (state == nullptr || !state->modem_detected) return;
    outb(state->base_port, '+'); outb(state->base_port, '+'); outb(state->base_port, '+');
    state->line_connected = false;
    state->dialup_connected = false;
}

struct Morse { char letter; const char* code; };
static constexpr Morse kMorse[] = {
    {'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."}, {'F', "..-."}, {'G', "--."}, {'H', "...."}, {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."}, {'M', "--"}, {'N', "-."}, {'O', "---"}, {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."}, {'S', "..."}, {'T', "-"}, {'U', "..-"}, {'V', "...-"}, {'W', ".--"}, {'X', "-..-"}, {'Y', "-.--"}, {'Z', "--.."}, {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."}
};

static bool same(const char* left, const char* right) {
    size_t i = 0;
    while (left[i] != 0 && left[i] == right[i]) ++i;
    return left[i] == 0 && right[i] == 0;
}

size_t encode_morse(const char* text, char* output, size_t capacity) {
    size_t written = 0;
    for (size_t i = 0; text != nullptr && text[i] != 0; ++i) {
        if (text[i] == ' ') { if (written + 3 < capacity) { output[written++] = '/'; output[written++] = ' '; } continue; }
        char upper = text[i] >= 'a' && text[i] <= 'z' ? static_cast<char>(text[i] - 32) : text[i];
        for (const Morse& item : kMorse) if (item.letter == upper) {
            for (size_t j = 0; item.code[j] != 0 && written + 1 < capacity; ++j) output[written++] = item.code[j];
            if (written + 1 < capacity) output[written++] = ' ';
            break;
        }
    }
    if (capacity != 0) output[written < capacity ? written : capacity - 1] = 0;
    return written;
}

bool send_morse(State* state, const char* text) {
    if (state == nullptr || !state->line_connected || text == nullptr) return false;
    char encoded[512];
    encode_morse(text, encoded, sizeof(encoded));
    for (size_t i = 0; encoded[i] != 0; ++i) outb(state->base_port, static_cast<uint8_t>(encoded[i]));
    outb(state->base_port, '\r');
    return true;
}

size_t receive_morse(State* state, char* output, size_t capacity) {
    if (state == nullptr || !state->line_connected || output == nullptr || capacity == 0) return 0;
    size_t count = 0;
    while ((inb(static_cast<uint16_t>(state->base_port + 5)) & 1) != 0 && count + 1 < capacity) {
        output[count++] = static_cast<char>(inb(state->base_port));
    }
    output[count] = 0;
    char decoded[512];
    decode_morse(output, decoded, sizeof(decoded));
    size_t decoded_length = 0;
    while (decoded[decoded_length] != 0 && decoded_length + 1 < capacity) { output[decoded_length] = decoded[decoded_length]; ++decoded_length; }
    output[decoded_length] = 0;
    return decoded_length;
}

size_t decode_morse(const char* code, char* output, size_t capacity) {
    size_t written = 0;
    size_t start = 0;
    for (size_t i = 0; ; ++i) {
        if (code[i] != ' ' && code[i] != '/' && code[i] != 0) continue;
        char token[8]; size_t length = i - start;
        if (length >= sizeof(token)) length = sizeof(token) - 1;
        for (size_t j = 0; j < length; ++j) token[j] = code[start + j]; token[length] = 0;
        if (length == 0 && code[i] == 0) break;
        if (code[i] == '/') { if (written + 1 < capacity) output[written++] = ' '; start = i + 1; continue; }
        for (const Morse& item : kMorse) if (same(item.code, token)) { if (written + 1 < capacity) output[written++] = item.letter; break; }
        start = i + 1;
        if (code[i] == 0) break;
    }
    if (capacity != 0) output[written < capacity ? written : capacity - 1] = 0;
    return written;
}

}
