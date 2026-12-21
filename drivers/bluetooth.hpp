// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::bluetooth {

struct BtDevice {
    bool valid;
    bool paired;
    int8_t rssi;
    uint8_t addr[6];
    char name[32];
};

struct BtStatus {
    bool present;
    bool radio_on;
    bool hci_ready;
    bool is_generic_hci;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t bd_addr[6];
    size_t discovered_count;
    char controller_name[48];
};

bool probe_and_init();
bool set_radio(bool on);
bool hci_reset();
size_t scan_nearby();
const BtDevice* discovered_device(size_t index);
const BtStatus& status();
void show_status();

} // namespace trist::drivers::bluetooth
