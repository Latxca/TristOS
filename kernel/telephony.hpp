#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::telephony {

struct State {
    uint16_t base_port;
    bool modem_detected;
    bool line_connected;
    bool dialup_connected;
};

void initialize(State* state);
void show_status(const State* state);
bool dial(State* state, const char* number);
void hangup(State* state);
size_t encode_morse(const char* text, char* output, size_t capacity);
size_t decode_morse(const char* code, char* output, size_t capacity);
bool send_morse(State* state, const char* text);
size_t receive_morse(State* state, char* output, size_t capacity);

}
