// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/xhci.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::drivers::xhci {
namespace {

ControllerStatus g_status{};

inline uint8_t mmio_read8(uint64_t base, uint32_t off) {
    return *reinterpret_cast<const volatile uint8_t*>(base + off);
}
inline uint32_t mmio_read32(uint64_t base, uint32_t off) {
    return *reinterpret_cast<const volatile uint32_t*>(base + off);
}
inline void mmio_write32(uint64_t base, uint32_t off, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + off) = val;
}

} // namespace

bool probe_and_init() {
    g_status = ControllerStatus{};

    // Find xHCI USB 3.x host controller (class 0x0C, subclass 0x03, prog_if 0x30)
    const pci::Device* dev = pci::find_by_class_progif(0x0Cu, 0x03u, 0x30u);
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);
    if (mmio == 0) return false;

    g_status.present = true;
    g_status.vendor_id = dev->vendor_id;
    g_status.device_id = dev->device_id;
    g_status.mmio_base = mmio;

    const uint8_t cap_length = mmio_read8(mmio, 0x00);
    const uint32_t hcsparams1 = mmio_read32(mmio, 0x04);
    g_status.max_slots = static_cast<uint8_t>(hcsparams1 & 0xFFu);
    g_status.max_ports = static_cast<uint8_t>((hcsparams1 >> 24) & 0xFFu);

    const uint64_t op_base = mmio + cap_length;
    const uint32_t usbsts = mmio_read32(op_base, 0x04);
    g_status.running = ((usbsts & 1u) == 0); // Bit 0 = HCHalted

    // If BIOS/UEFI halted controller, leave ports readable without clobbering firmware handoff
    // unless Run/Stop is requested; ensure port power / link state inspection is safe.
    if ((mmio_read32(op_base, 0x00) & 1u) != 0) {
        g_status.running = true;
    }

    const uint8_t capped_ports = (g_status.max_ports > 32u) ? 32u : g_status.max_ports;
    for (uint8_t p = 0; p < capped_ports; ++p) {
        const uint32_t portsc = mmio_read32(op_base, 0x400u + static_cast<uint32_t>(p) * 0x10u);
        const bool connected = (portsc & 1u) != 0; // CCS
        if (connected) {
            ++g_status.connected_ports;
            const uint8_t speed = static_cast<uint8_t>((portsc >> 10) & 0x0Fu);
            if (speed >= 4u) ++g_status.usb3_ports;
            else ++g_status.usb2_ports;
        }
    }
    return true;
}

const ControllerStatus& status() {
    return g_status;
}

void show_ports() {
    if (!g_status.present) {
        console_write_line("xHCI USB 3.1: controller not detected");
        return;
    }
    console_write("xHCI USB 3.1 Gen 1/2.0: PCI ");
    console_write_hex(g_status.vendor_id);
    console_write(":");
    console_write_hex(g_status.device_id);
    console_write("  ports=");
    console_write_dec(g_status.max_ports);
    console_write("  connected=");
    console_write_dec(g_status.connected_ports);
    console_write(" (USB3=");
    console_write_dec(g_status.usb3_ports);
    console_write(", USB2=");
    console_write_dec(g_status.usb2_ports);
    console_write_line(")");
}

} // namespace trist::drivers::xhci
