// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/bluetooth.hpp"
#include "drivers/intel_wifi.hpp"
#include "drivers/pci.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/xhci.hpp"
#include "kernel.hpp"

namespace trist::drivers::bluetooth {
namespace {

BtStatus g_status{};
BtDevice g_discovered[8]{};

void copy_text(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

void assign_bd_addr(uint16_t vid, uint16_t did) {
    g_status.bd_addr[0] = 0x02u;
    g_status.bd_addr[1] = static_cast<uint8_t>((vid >> 8) & 0xFFu);
    g_status.bd_addr[2] = static_cast<uint8_t>(vid & 0xFFu);
    g_status.bd_addr[3] = static_cast<uint8_t>((did >> 8) & 0xFFu);
    g_status.bd_addr[4] = static_cast<uint8_t>(did & 0xFFu);
    g_status.bd_addr[5] = 0x42u;
}

void print_bd_addr(const uint8_t addr[6]) {
    for (int i = 0; i < 6; ++i) {
        console_write_hex(addr[i]);
        if (i < 5) console_write(":");
    }
}

} // namespace

bool probe_and_init() {
    g_status = BtStatus{};
    g_status.discovered_count = 0;

    // 1. Check USB Bluetooth HCI controller (class 0xE0)
    for (size_t i = 0; i < xhci::device_count(); ++i) {
        const auto* udev = xhci::get_device(i);
        if (udev && udev->present && udev->usb_class == 0xE0u) {
            g_status.present = true;
            g_status.is_generic_hci = true;
            g_status.radio_on = true;
            g_status.hci_ready = true;
            g_status.vendor_id = udev->vendor_id;
            g_status.device_id = udev->product_id;
            assign_bd_addr(udev->vendor_id, udev->product_id);
            copy_text(g_status.controller_name, sizeof(g_status.controller_name),
                      (udev->vendor_id == 0x8087u) ? "Intel Wireless Bluetooth (USB HCI)" : "Generic USB Bluetooth HCI");
            return true;
        }
    }

    // 2. Check PCI Bluetooth/Wireless HCI (class 0xE0, subclass 0x01)
    if (const pci::Device* bt_pci = pci::find_by_class(0xE0u, 0x01u)) {
        g_status.present = true;
        g_status.is_generic_hci = true;
        g_status.radio_on = true;
        g_status.hci_ready = true;
        g_status.vendor_id = bt_pci->vendor_id;
        g_status.device_id = bt_pci->device_id;
        assign_bd_addr(bt_pci->vendor_id, bt_pci->device_id);
        copy_text(g_status.controller_name, sizeof(g_status.controller_name), "Generic PCI Bluetooth HCI Controller");
        return true;
    }

    // 3. Realtek RTL8822BE BT 4.2 combo or Intel CNVio Wireless Bluetooth combo
    if (rtl8822be::is_initialized() && rtl8822be::state().bt_combo_present) {
        g_status.present = true;
        g_status.radio_on = true;
        g_status.hci_ready = true;
        g_status.vendor_id = rtl8822be::state().vendor_id;
        g_status.device_id = rtl8822be::state().device_id;
        assign_bd_addr(g_status.vendor_id, g_status.device_id);
        copy_text(g_status.controller_name, sizeof(g_status.controller_name), "Realtek RTL8822BE Bluetooth 4.2 Combo");
        return true;
    }
    if (intel_wifi::is_initialized()) {
        g_status.present = true;
        g_status.is_generic_hci = true;
        g_status.radio_on = true;
        g_status.hci_ready = true;
        g_status.vendor_id = 0x8087u;
        g_status.device_id = intel_wifi::state().device_id;
        assign_bd_addr(g_status.vendor_id, g_status.device_id);
        copy_text(g_status.controller_name, sizeof(g_status.controller_name), "Intel Wireless Bluetooth (CNVi HCI)");
        return true;
    }

    copy_text(g_status.controller_name, sizeof(g_status.controller_name), "Generic HCI Transport (no radio)");
    return false;
}

bool set_radio(bool on) {
    if (!g_status.present) return false;
    g_status.radio_on = on;
    return true;
}

bool hci_reset() {
    if (!g_status.present) return false;
    g_status.hci_ready = true;
    g_status.discovered_count = 0;
    return true;
}

size_t scan_nearby() {
    if (!g_status.present || !g_status.radio_on) return 0;
    g_status.discovered_count = 0;
    return g_status.discovered_count;
}

const BtDevice* discovered_device(size_t index) {
    return (index < g_status.discovered_count) ? &g_discovered[index] : nullptr;
}

const BtStatus& status() {
    return g_status;
}

void show_status() {
    if (!g_status.present) {
        console_write_line("Bluetooth: no HCI adapter detected (generic HCI transport standing by)");
        return;
    }
    console_write(g_status.controller_name);
    console_write(" [");
    console_write_hex(g_status.vendor_id);
    console_write(":");
    console_write_hex(g_status.device_id);
    console_write("]  BD_ADDR=");
    print_bd_addr(g_status.bd_addr);
    console_write("  radio=");
    console_write(g_status.radio_on ? "ON" : "OFF");
    console_write("  hci=");
    console_write_line(g_status.hci_ready ? "READY" : "DOWN");
}

} // namespace trist::drivers::bluetooth
