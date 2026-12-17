// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::telephony {

struct State {
    uint16_t base_port;
    bool modem_detected;
    bool line_connected;
    bool dialup_connected;
    bool lcp_open;
    bool ipcp_open;
    uint8_t local_ip[4];
    uint8_t peer_ip[4];
    uint8_t dns_ip[4];
    uint32_t peer_mru;
    uint32_t ppp_tx_frames;
    uint32_t ppp_rx_frames;
};

void initialize(State* state);
void show_status(const State* state);
bool dial(State* state, const char* number);
void hangup(State* state);
bool negotiate_ppp(State* state, const char* username = "tristos", const char* password = "", uint32_t timeout_ms = 1500);
bool send_ppp_ip_packet(State* state, const uint8_t* ipv4_pkt, size_t len);
size_t receive_ppp_ip_packet(State* state, uint8_t* out_pkt, size_t max_len);

size_t encode_morse(const char* text, char* output, size_t capacity);
size_t decode_morse(const char* code, char* output, size_t capacity);
size_t decode_analog_samples(const int16_t* pcm_samples, size_t sample_count, uint32_t sample_rate_hz, char* out_morse, size_t morse_cap, char* out_text, size_t text_cap);
bool send_morse(State* state, const char* text);
size_t receive_morse(State* state, char* output, size_t capacity);

}
