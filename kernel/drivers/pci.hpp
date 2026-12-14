// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::pci {

inline constexpr size_t kMaxPciDevices = 32;

struct Device {
    uint8_t bus;
    uint8_t slot;
    uint8_t func;
    uint16_t vendor_id;
    uint16_t device_id;
    uint8_t class_code;
    uint8_t subclass;
    uint8_t prog_if;
    uint8_t irq_line;
    uint32_t bar[6];
};

uint32_t read_config32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void write_config32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset, uint32_t value);
uint16_t read_config16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t offset);
void enable_bus_mastering(const Device& dev);

void scan();
size_t device_count();
const Device* get_device(size_t index);
const Device* find_device(uint16_t vendor_id, uint16_t device_id);
const Device* find_by_class(uint8_t class_code, uint8_t subclass);
uint64_t bar_address(const Device& dev, size_t bar_index);

} // namespace trist::drivers::pci
