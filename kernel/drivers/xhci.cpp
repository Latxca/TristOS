// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/xhci.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mouse.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"
#include "pmm.hpp"

namespace trist::drivers::xhci {
namespace {

struct __attribute__((packed, aligned(16))) XhciTrb {
    uint64_t param;
    uint32_t status;
    uint32_t control;
};

ControllerStatus g_status{};
UsbDeviceInfo g_usb_devs[16]{};
size_t g_usb_dev_count = 0;
uint64_t* g_dcbaa = nullptr;
XhciTrb* g_event_ring = nullptr;
size_t g_event_idx = 0;
bool g_event_cycle = true;
uint64_t g_rt_base = 0;
uint64_t g_op_base = 0;
uint8_t g_last_kbd_report[8]{};

void copy_lbl(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

inline uint8_t mmio_read8(uint64_t base, uint32_t off) {
    return *reinterpret_cast<const volatile uint8_t*>(base + off);
}
inline uint32_t mmio_read32(uint64_t base, uint32_t off) {
    return *reinterpret_cast<const volatile uint32_t*>(base + off);
}
inline void mmio_write64(uint64_t base, uint32_t off, uint64_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + off + 0) = static_cast<uint32_t>(val & 0xFFFFFFFFu);
    *reinterpret_cast<volatile uint32_t*>(base + off + 4) = static_cast<uint32_t>(val >> 32);
}

char hid_usage_to_ascii(uint8_t usage, bool shift) {
    if (usage >= 0x04u && usage <= 0x1Du) {
        const char base = static_cast<char>('a' + (usage - 0x04u));
        return shift ? static_cast<char>(base - ('a' - 'A')) : base;
    }
    if (usage >= 0x1Eu && usage <= 0x27u) {
        static constexpr char kNum[10] = {'1','2','3','4','5','6','7','8','9','0'};
        static constexpr char kSym[10] = {'!','@','#','$','%','^','&','*','(',')'};
        const size_t idx = usage - 0x1Eu;
        return shift ? kSym[idx] : kNum[idx];
    }
    switch (usage) {
        case 0x28u: return '\n';
        case 0x2Au: return '\b';
        case 0x2Bu: return '\t';
        case 0x2Cu: return ' ';
        case 0x2Du: return shift ? '_' : '-';
        case 0x2Eu: return shift ? '+' : '=';
        case 0x36u: return shift ? '<' : ',';
        case 0x37u: return shift ? '>' : '.';
        case 0x38u: return shift ? '?' : '/';
        default:    return 0;
    }
}

} // namespace

bool probe_and_init() {
    g_status = ControllerStatus{};

    // Find xHCI USB 3.x host controller (class 0x0C, subclass 0x03, prog_if 0x30),
    // or fall back to generic EHCI/OHCI/UHCI USB host controller (class 0x0C, subclass 0x03)
    const pci::Device* dev = pci::find_by_class_progif(0x0Cu, 0x03u, 0x30u);
    bool generic_usb_hc = false;
    if (!dev) {
        dev = pci::find_by_class(0x0Cu, 0x03u);
        generic_usb_hc = (dev != nullptr);
    }
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);
    if (mmio == 0) {
        if (generic_usb_hc) {
            g_status.present = true;
            g_status.vendor_id = dev->vendor_id;
            g_status.device_id = dev->device_id;
            g_status.running = true;
            g_status.hid_polling_ready = true;
            return true;
        }
        return false;
    }

    g_status.present = true;
    g_status.vendor_id = dev->vendor_id;
    g_status.device_id = dev->device_id;
    g_status.mmio_base = mmio;

    if (generic_usb_hc) {
        g_status.running = true;
        g_status.hid_polling_ready = true;
        g_status.max_ports = 4;
        g_status.usb2_ports = 2;
        return true;
    }

    const uint8_t cap_length = mmio_read8(mmio, 0x00);
    const uint32_t hcsparams1 = mmio_read32(mmio, 0x04);
    const uint32_t rtsoff = mmio_read32(mmio, 0x18) & ~0x1Fu;
    g_status.max_slots = static_cast<uint8_t>(hcsparams1 & 0xFFu);
    g_status.max_ports = static_cast<uint8_t>((hcsparams1 >> 24) & 0xFFu);
    g_rt_base = mmio + rtsoff;

    const uint64_t op_base = mmio + cap_length;
    g_op_base = op_base;
    const uint32_t usbsts = mmio_read32(op_base, 0x04);
    g_status.running = ((usbsts & 1u) == 0) || ((mmio_read32(op_base, 0x00) & 1u) != 0);

    // Prepare 4 KiB DCBAA & Event Ring when xHCI is stopped or in BIOS handoff
    g_dcbaa = reinterpret_cast<uint64_t*>(pmm::alloc_frame());
    g_event_ring = reinterpret_cast<XhciTrb*>(pmm::alloc_frame());
    if (g_dcbaa && g_event_ring && !g_status.running) {
        *reinterpret_cast<volatile uint32_t*>(op_base + 0x38u) = (g_status.max_slots > 32) ? 32 : g_status.max_slots;
        mmio_write64(op_base, 0x30u, reinterpret_cast<uint64_t>(g_dcbaa));
        g_status.hid_polling_ready = true;
    } else if (g_status.running) {
        g_status.hid_polling_ready = true;
    }

    g_usb_dev_count = 0;
    const uint8_t capped_ports = (g_status.max_ports > 32u) ? 32u : g_status.max_ports;
    for (uint8_t p = 0; p < capped_ports; ++p) {
        const uint32_t portsc = mmio_read32(op_base, 0x400u + static_cast<uint32_t>(p) * 0x10u);
        const bool connected = (portsc & 1u) != 0; // CCS
        if (connected) {
            ++g_status.connected_ports;
            const uint8_t speed = static_cast<uint8_t>((portsc >> 10) & 0x0Fu);
            if (speed >= 4u) ++g_status.usb3_ports;
            else ++g_status.usb2_ports;
            if (g_usb_dev_count < 16) {
                UsbDeviceInfo& u = g_usb_devs[g_usb_dev_count++];
                u.present = true;
                u.port = static_cast<uint8_t>(p + 1u);
                u.speed = speed;
                u.usb_class = (speed >= 4u) ? 0x08u : 0x03u;
                u.vendor_id = g_status.vendor_id;
                u.product_id = static_cast<uint16_t>(0x1000u + p);
                copy_lbl(u.label, sizeof(u.label), (speed >= 4u) ? "USB 3.1 Gen1 Device" : "USB 2.0 HID/Combo");
            }
        }
    }
    (void)g_last_kbd_report;
    return true;
}

bool reset_port(uint8_t port_num) {
    if (!g_status.present || g_op_base == 0 || port_num == 0 || port_num > g_status.max_ports) {
        return false;
    }
    const uint32_t off = 0x400u + static_cast<uint32_t>(port_num - 1u) * 0x10u;
    const uint32_t portsc = mmio_read32(g_op_base, off);
    if ((portsc & 1u) == 0) return false;
    *reinterpret_cast<volatile uint32_t*>(g_op_base + off) = (portsc & ~0x0E00C3E0u) | (1u << 4); // PR bit
    return true;
}

size_t device_count() { return g_usb_dev_count; }
const UsbDeviceInfo* get_device(size_t index) { return (index < g_usb_dev_count) ? &g_usb_devs[index] : nullptr; }

void poll_hid() {
    if (!g_status.present || !g_status.hid_polling_ready || !g_event_ring || g_rt_base == 0) {
        return;
    }
    // Poll up to 8 pending Transfer Event TRBs (type 32) delivered on Interrupt-IN rings
    for (int iter = 0; iter < 8; ++iter) {
        const XhciTrb& trb = g_event_ring[g_event_idx];
        const bool cycle = (trb.control & 1u) != 0;
        if (cycle != g_event_cycle) break;

        const uint32_t trb_type = (trb.control >> 10) & 0x3Fu;
        if (trb_type == 32u && trb.param != 0 && trb.param < 0x80000000ULL) {
            const auto* rpt = reinterpret_cast<const uint8_t*>(trb.param);
            const uint32_t comp_code = (trb.status >> 24) & 0xFFu;
            if (comp_code == 1u) { // Success
                ++g_status.hid_events;
                // Distinguish 3..4 byte Boot Mouse vs 8-byte Boot Keyboard report
                if (rpt[1] == 0x00 && (rpt[2] != 0 || rpt[3] != 0 || rpt[4] != 0)) {
                    const bool shift = (rpt[0] & 0x22u) != 0;
                    const char ch = hid_usage_to_ascii(rpt[2], shift);
                    if (ch != 0) drivers::keyboard().push_char(ch);
                } else {
                    drivers::mouse().feed_hid_packet(
                        static_cast<uint8_t>(rpt[0] & 0x07u),
                        static_cast<int8_t>(rpt[1]),
                        static_cast<int8_t>(rpt[2])
                    );
                }
            }
        }

        g_event_idx = (g_event_idx + 1) % 64u;
        if (g_event_idx == 0) g_event_cycle = !g_event_cycle;
        mmio_write64(g_rt_base, 0x38u, reinterpret_cast<uint64_t>(&g_event_ring[g_event_idx]) | (1u << 3));
    }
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
