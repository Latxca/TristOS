// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::xhci {

struct ControllerStatus {
    bool present;
    bool running;
    bool hid_polling_ready;
    uint16_t vendor_id;
    uint16_t device_id;
    uint64_t mmio_base;
    uint8_t max_slots;
    uint8_t max_ports;
    uint8_t connected_ports;
    uint8_t usb3_ports;
    uint8_t usb2_ports;
    uint32_t hid_events;
};

bool probe_and_init();
void poll_hid();
const ControllerStatus& status();
void show_ports();

} // namespace trist::drivers::xhci
