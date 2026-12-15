// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::pmm {

inline constexpr uint64_t kPageSize = 4096ULL;
// Manage up to 256 MiB of physical RAM (65536 frames -> 8 KiB bitmap)
inline constexpr size_t kMaxFrames = 65536;

void init(uint64_t boot_info_ptr = 0);
uint64_t total_memory_bytes();
uint64_t free_frame_count();
uint64_t used_frame_count();

uint64_t alloc_frame();
void free_frame(uint64_t phys_addr);

// Kernel dynamic heap (page-backed)
void* kmalloc(size_t size);
void kfree(void* ptr);

} // namespace trist::pmm
