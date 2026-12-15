// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#pragma once

#include "uefi.hpp"
#include <cstddef>
#include <cstdint>

namespace trist::uefi {

inline constexpr uint32_t kBootInfoMagic = 0x54525354u; // "TRST"
inline constexpr uint32_t kBootInfoVersion = 1u;

struct FramebufferInfo {
    uint64_t base_addr = 0;
    uint64_t buffer_size = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t pixels_per_scanline = 0;
    uint32_t pixel_format = 0;
};

struct MemoryMapInfo {
    const void* descriptors = nullptr;
    size_t map_size = 0;
    size_t map_key = 0;
    size_t descriptor_size = 0;
    uint32_t descriptor_version = 0;
};

struct BootInfo {
    uint32_t magic = kBootInfoMagic;
    uint32_t version = kBootInfoVersion;
    SecureBootStatus secure_boot{};
    MemoryMapInfo memory_map{};
    FramebufferInfo framebuffer{};
    uint64_t acpi_rsdp_addr = 0;
    uint64_t smbios_addr = 0;
    uint64_t kernel_entry_addr = 0x100000ULL;
    uint64_t kernel_size = 0;
};

} // namespace trist::uefi
