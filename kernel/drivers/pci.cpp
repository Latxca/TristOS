// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "pci.hpp"

namespace trist::drivers::pci {
namespace {

inline constexpr uint16_t kConfigAddrPort = 0xCF8;
inline constexpr uint16_t kConfigDataPort = 0xCFC;

Device g_devices[kMaxPciDevices]{};
size_t g_device_count = 0;

inline void outl(uint16_t port, uint32_t val) {
    asm volatile("outl %0, %1" : : "a"(val), "Nd"(port));
}

inline uint32_t inl(uint16_t port) {
    uint32_t val;
    asm volatile("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

uint32_t make_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    return (1u << 31) |
           (static_cast<uint32_t>(bus) << 16) |
           (static_cast<uint32_t>(slot & 0x1Fu) << 11) |
           (static_cast<uint32_t>(func & 0x07u) << 8) |
           (static_cast<uint32_t>(offset) & 0xFCu);
}

void probe_function(uint8_t bus, uint8_t slot, uint8_t func) {
    if (g_device_count >= kMaxPciDevices) return;

    const uint32_t id = read_config32(bus, slot, func, 0x00);
    const uint16_t vendor = static_cast<uint16_t>(id & 0xFFFFu);
    if (vendor == 0xFFFFu || vendor == 0x0000u) return;

    const uint16_t device = static_cast<uint16_t>((id >> 16) & 0xFFFFu);
    const uint32_t class_reg = read_config32(bus, slot, func, 0x08);
    const uint32_t intr_reg = read_config32(bus, slot, func, 0x3C);

    Device& d = g_devices[g_device_count++];
    d.bus = bus;
    d.slot = slot;
    d.func = func;
    d.vendor_id = vendor;
    d.device_id = device;
    d.class_code = static_cast<uint8_t>((class_reg >> 24) & 0xFFu);
    d.subclass = static_cast<uint8_t>((class_reg >> 16) & 0xFFu);
    d.prog_if = static_cast<uint8_t>((class_reg >> 8) & 0xFFu);
    d.irq_line = static_cast<uint8_t>(intr_reg & 0xFFu);

    for (size_t b = 0; b < 6; ++b) {
        d.bar[b] = read_config32(bus, slot, func, static_cast<uint8_t>(0x10 + b * 4));
    }
}

} // namespace

uint32_t read_config32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    outl(kConfigAddrPort, make_addr(bus, slot, func, offset));
    return inl(kConfigDataPort);
}

void write_config32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value) {
    outl(kConfigAddrPort, make_addr(bus, slot, func, offset));
    outl(kConfigDataPort, value);
}

uint16_t read_config16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    const uint32_t val = read_config32(bus, slot, func, offset);
    return static_cast<uint16_t>((val >> ((offset & 2u) * 8u)) & 0xFFFFu);
}

void write_config16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint16_t value) {
    const uint32_t shift = (offset & 2u) * 8u;
    uint32_t cur = read_config32(bus, slot, func, offset);
    cur &= ~(0xFFFFu << shift);
    cur |= (static_cast<uint32_t>(value) << shift);
    write_config32(bus, slot, func, offset, cur);
}

uint8_t read_config8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset) {
    const uint32_t val = read_config32(bus, slot, func, offset);
    return static_cast<uint8_t>((val >> ((offset & 3u) * 8u)) & 0xFFu);
}

void enable_bus_mastering(const Device& dev) {
    uint32_t cmd = read_config32(dev.bus, dev.slot, dev.func, 0x04);
    cmd |= (1u << 1) | (1u << 2); // Memory Space + Bus Master Enable
    write_config32(dev.bus, dev.slot, dev.func, 0x04, cmd);
}

void enable_io_and_mem(const Device& dev) {
    uint32_t cmd = read_config32(dev.bus, dev.slot, dev.func, 0x04);
    cmd |= (1u << 0) | (1u << 1) | (1u << 2); // I/O + Memory Space + Bus Master Enable
    write_config32(dev.bus, dev.slot, dev.func, 0x04, cmd);
}

void scan() {
    g_device_count = 0;
    for (uint16_t bus = 0; bus < 256; ++bus) {
        for (uint8_t slot = 0; slot < 32; ++slot) {
            const uint32_t id = read_config32(static_cast<uint8_t>(bus), slot, 0, 0x00);
            if ((id & 0xFFFFu) == 0xFFFFu) continue;
            probe_function(static_cast<uint8_t>(bus), slot, 0);
            const uint8_t hdr = static_cast<uint8_t>((read_config32(static_cast<uint8_t>(bus), slot, 0, 0x0C) >> 16) & 0xFFu);
            if (hdr & 0x80u) {
                for (uint8_t func = 1; func < 8; ++func) {
                    probe_function(static_cast<uint8_t>(bus), slot, func);
                }
            }
        }
    }
}

size_t device_count() {
    return g_device_count;
}

const Device* get_device(size_t index) {
    return (index < g_device_count) ? &g_devices[index] : nullptr;
}

const Device* find_device(uint16_t vendor_id, uint16_t device_id) {
    for (size_t i = 0; i < g_device_count; ++i) {
        if (g_devices[i].vendor_id == vendor_id && g_devices[i].device_id == device_id) {
            return &g_devices[i];
        }
    }
    return nullptr;
}

const Device* find_by_class(uint8_t class_code, uint8_t subclass) {
    for (size_t i = 0; i < g_device_count; ++i) {
        if (g_devices[i].class_code == class_code && g_devices[i].subclass == subclass) {
            return &g_devices[i];
        }
    }
    return nullptr;
}

const Device* find_by_class_progif(uint8_t class_code, uint8_t subclass, uint8_t prog_if, size_t start_index, size_t* out_next_index) {
    for (size_t i = start_index; i < g_device_count; ++i) {
        if (g_devices[i].class_code == class_code &&
            g_devices[i].subclass == subclass &&
            (prog_if == 0xFFu || g_devices[i].prog_if == prog_if)) {
            if (out_next_index) *out_next_index = i + 1;
            return &g_devices[i];
        }
    }
    if (out_next_index) *out_next_index = g_device_count;
    return nullptr;
}

uint64_t bar_address(const Device& dev, size_t bar_index) {
    if (bar_index >= 6) return 0;
    const uint32_t bar = dev.bar[bar_index];
    if ((bar & 1u) != 0) {
        return static_cast<uint64_t>(bar & ~0x3u);
    }
    const uint32_t type = (bar >> 1) & 0x3u;
    uint64_t addr = static_cast<uint64_t>(bar & ~0xFu);
    if (type == 0x2u && bar_index + 1 < 6) {
        addr |= (static_cast<uint64_t>(dev.bar[bar_index + 1]) << 32);
    }
    return addr;
}

} // namespace trist::drivers::pci
