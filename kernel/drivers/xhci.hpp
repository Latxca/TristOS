// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::xhci {

struct UsbDeviceInfo {
    bool present;
    uint8_t port;
    uint8_t speed;      // 1=Full, 2=Low, 3=High(USB2), 4=Super(USB3)
    uint8_t usb_class;  // 0x03 HID, 0x08 MSC, 0x09 Hub, 0x0E UVC Video, 0xE0 Wireless/BT
    uint16_t vendor_id;
    uint16_t product_id;
    char label[32];
};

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
bool reset_port(uint8_t port_num);
size_t device_count();
const UsbDeviceInfo* get_device(size_t index);
const ControllerStatus& status();
void show_ports();

} // namespace trist::drivers::xhci
