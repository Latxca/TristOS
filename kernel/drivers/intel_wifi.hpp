// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::intel_wifi {

struct IntelWifiState {
    bool present;
    bool initialized;
    bool rf_enabled;
    bool link_up;
    uint16_t vendor_id;
    uint16_t device_id;
    uint32_t hw_rev;
    uint64_t mmio_base;
    uint8_t mac[6];
    uint8_t channel;
    char model_name[48];
    char ssid[33];
    uint64_t tx_frames;
    uint64_t rx_frames;
};

bool probe_and_init();
bool is_initialized();
const IntelWifiState& state();
void get_mac(uint8_t out_mac[6]);
bool transmit(const uint8_t* frame, size_t len);
size_t poll_receive(uint8_t* out_frame, size_t max_len);
void set_rf_enabled(bool enabled);
void disconnect_link();
bool connect_wpa2(const char* ssid, const char* passphrase);
void show_status();

} // namespace trist::drivers::intel_wifi
