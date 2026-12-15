// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::rtl8822be {

struct WifiState {
    bool present;
    bool initialized;
    bool rf_enabled;
    bool link_up;
    bool bt_combo_present;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint8_t mac[6];
    uint8_t channel;
    char ssid[33];
    uint64_t tx_frames;
    uint64_t rx_frames;
};

bool probe_and_init();
bool is_initialized();
const WifiState& state();
void get_mac(uint8_t out_mac[6]);

// Packet TX/RX hooks for trist::net
bool transmit(const uint8_t* frame, size_t len);
size_t poll_receive(uint8_t* out_frame, size_t max_len);

// Radio & Network Safety disconnect controls
void set_rf_enabled(bool enabled);
void disconnect_link();
bool connect_network(const char* ssid);
void show_status();

} // namespace trist::drivers::rtl8822be
