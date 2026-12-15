// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "pmm.hpp"
#include "uefi_boot.hpp"
#include "vm.hpp"

extern "C" {
extern uint8_t _kernel_start[];
extern uint8_t _kernel_end[];
}

namespace trist::pmm {
namespace {

struct E820Entry {
    uint64_t base;
    uint64_t length;
    uint32_t type;
    uint32_t attributes;
} __attribute__((packed));

struct EfiMemDescriptorHeader {
    uint32_t type;
    uint32_t pad;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t number_of_pages;
    uint64_t attribute;
};

// 1 bit per 4 KiB frame: 1 = used/reserved, 0 = free
uint64_t g_bitmap[kMaxFrames / 64]{};
uint64_t g_total_bytes = 0;
uint64_t g_free_frames = 0;
uint64_t g_total_usable_frames = 0;

// Simple page-backed kernel heap
inline constexpr size_t kHeapBlocks = 256;
struct HeapAlloc {
    void* ptr;
    size_t pages;
    bool in_use;
};
HeapAlloc g_heap_allocs[kHeapBlocks]{};

void set_bit(size_t frame) {
    if (frame < kMaxFrames) {
        const size_t word = frame / 64;
        const size_t bit = frame % 64;
        if ((g_bitmap[word] & (1ULL << bit)) == 0) {
            g_bitmap[word] |= (1ULL << bit);
            if (g_free_frames > 0) --g_free_frames;
        }
    }
}

void clear_bit(size_t frame) {
    if (frame < kMaxFrames) {
        const size_t word = frame / 64;
        const size_t bit = frame % 64;
        if ((g_bitmap[word] & (1ULL << bit)) != 0) {
            g_bitmap[word] &= ~(1ULL << bit);
            ++g_free_frames;
        }
    }
}

bool test_bit(size_t frame) {
    if (frame >= kMaxFrames) return true;
    return (g_bitmap[frame / 64] & (1ULL << (frame % 64))) != 0;
}

void mark_range_free(uint64_t base, uint64_t length) {
    uint64_t start = (base + kPageSize - 1) & ~(kPageSize - 1);
    uint64_t end = (base + length) & ~(kPageSize - 1);
    for (uint64_t addr = start; addr < end; addr += kPageSize) {
        const size_t frame = static_cast<size_t>(addr / kPageSize);
        if (frame >= kMaxFrames) break;
        if (test_bit(frame)) {
            clear_bit(frame);
            ++g_total_usable_frames;
        }
    }
}

void mark_range_used(uint64_t base, uint64_t length) {
    uint64_t start = base & ~(kPageSize - 1);
    uint64_t end = (base + length + kPageSize - 1) & ~(kPageSize - 1);
    for (uint64_t addr = start; addr < end; addr += kPageSize) {
        const size_t frame = static_cast<size_t>(addr / kPageSize);
        if (frame >= kMaxFrames) break;
        set_bit(frame);
    }
}

uint64_t vm_alloc_cb(void*) {
    return alloc_frame();
}

void vm_free_cb(void*, uint64_t phys) {
    free_frame(phys);
}

} // namespace

void init(uint64_t boot_info_ptr) {
    for (size_t i = 0; i < kMaxFrames / 64; ++i) {
        g_bitmap[i] = ~0ULL; // Default all frames reserved
    }
    g_free_frames = 0;
    g_total_usable_frames = 0;
    g_total_bytes = 0;

    bool parsed_uefi = false;
    if (boot_info_ptr != 0) {
        const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
        if (bi->magic == trist::uefi::kBootInfoMagic &&
            bi->memory_map.descriptors != nullptr &&
            bi->memory_map.descriptor_size >= sizeof(EfiMemDescriptorHeader) &&
            bi->memory_map.map_size >= bi->memory_map.descriptor_size) {
            const auto* base = static_cast<const uint8_t*>(bi->memory_map.descriptors);
            for (size_t off = 0; off + bi->memory_map.descriptor_size <= bi->memory_map.map_size;
                 off += bi->memory_map.descriptor_size) {
                const auto* desc = reinterpret_cast<const EfiMemDescriptorHeader*>(base + off);
                const uint64_t len = desc->number_of_pages * kPageSize;
                // Reclaimable / usable RAM types (LoaderCode=1, LoaderData=2, BSCode=3, BSData=4, Conventional=7)
                if (desc->type == 1 || desc->type == 2 || desc->type == 3 || desc->type == 4 || desc->type == 7) {
                    g_total_bytes += len;
                    if (desc->type == 7 && desc->physical_start >= 0x00100000ULL) {
                        mark_range_free(desc->physical_start, len);
                    }
                }
            }
            parsed_uefi = (g_total_bytes > 0);
        }
    }

    if (!parsed_uefi) {
        const uint16_t count = *reinterpret_cast<volatile uint16_t*>(0x7000);
        const auto* entries = reinterpret_cast<const E820Entry*>(0x7002);

        if (count > 0 && count <= 64) {
            for (uint16_t i = 0; i < count; ++i) {
                if (entries[i].type == 1 && entries[i].length > 0) {
                    g_total_bytes += entries[i].length;
                    mark_range_free(entries[i].base, entries[i].length);
                }
            }
        } else {
            g_total_bytes = 64ULL * 1024 * 1024;
            mark_range_free(0x01000000ULL, 48ULL * 1024 * 1024);
        }
    }

    // Reserve low memory (0..1 MiB: IVT, BDA, BIOS, stage2, page tables, VGA)
    mark_range_used(0, 0x00100000ULL);

    // Reserve kernel image + BSS (+ 64 KiB safety margin)
    const uint64_t kstart = reinterpret_cast<uint64_t>(_kernel_start);
    const uint64_t kend = reinterpret_cast<uint64_t>(_kernel_end);
    if (kend > kstart) {
        mark_range_used(kstart, (kend - kstart) + 65536ULL);
    } else {
        mark_range_used(0x00100000ULL, 16ULL * 1024 * 1024);
    }

    // Reserve pristine UEFI-staged KERNEL.BIN & BOOTX64.EFI payloads for setup.texe ESP installer
    if (boot_info_ptr != 0) {
        const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
        if (bi->magic == trist::uefi::kBootInfoMagic) {
            if (bi->kernel_file_addr != 0 && bi->kernel_size > 0) {
                mark_range_used(bi->kernel_file_addr, bi->kernel_size);
            }
            if (bi->efi_loader_addr != 0 && bi->efi_loader_size > 0) {
                mark_range_used(bi->efi_loader_addr, bi->efi_loader_size);
            }
        }
    }

    // Wire virtual memory subsystem to boot CR3 and PMM frame allocator
    trist::vm::Config vm_cfg{};
    vm_cfg.kernel_cr3_phys = trist::vm::current_cr3();
    vm_cfg.hhdm_offset = 0; // Identity-mapped first 4 GiB
    vm_cfg.alloc_frame = vm_alloc_cb;
    vm_cfg.free_frame = vm_free_cb;
    vm_cfg.allocator_ctx = nullptr;
    (void)trist::vm::init(vm_cfg);
}

uint64_t total_memory_bytes() {
    return g_total_bytes;
}

uint64_t free_frame_count() {
    return g_free_frames;
}

uint64_t used_frame_count() {
    return (g_total_usable_frames >= g_free_frames) ? (g_total_usable_frames - g_free_frames) : 0;
}

uint64_t alloc_frame() {
    for (size_t w = 0; w < kMaxFrames / 64; ++w) {
        if (g_bitmap[w] != ~0ULL) {
            for (size_t b = 0; b < 64; ++b) {
                if ((g_bitmap[w] & (1ULL << b)) == 0) {
                    const size_t frame = w * 64 + b;
                    set_bit(frame);
                    auto* ptr = reinterpret_cast<uint8_t*>(static_cast<uint64_t>(frame) * kPageSize);
                    for (size_t k = 0; k < kPageSize; ++k) ptr[k] = 0;
                    return static_cast<uint64_t>(frame) * kPageSize;
                }
            }
        }
    }
    return 0;
}

void free_frame(uint64_t phys_addr) {
    const size_t frame = static_cast<size_t>(phys_addr / kPageSize);
    if (frame >= 256 && frame < kMaxFrames) { // Never free < 1 MiB
        clear_bit(frame);
    }
}

void* kmalloc(size_t size) {
    if (size == 0) return nullptr;
    const size_t pages = (size + kPageSize - 1) / kPageSize;

    // Find contiguous free frames
    size_t run = 0;
    size_t start_frame = 0;
    for (size_t f = 256; f < kMaxFrames; ++f) {
        if (!test_bit(f)) {
            if (run == 0) start_frame = f;
            ++run;
            if (run == pages) {
                for (size_t i = 0; i < pages; ++i) set_bit(start_frame + i);
                void* ptr = reinterpret_cast<void*>(static_cast<uint64_t>(start_frame) * kPageSize);
                auto* bytes = static_cast<uint8_t*>(ptr);
                for (size_t k = 0; k < pages * kPageSize; ++k) bytes[k] = 0;
                for (size_t s = 0; s < kHeapBlocks; ++s) {
                    if (!g_heap_allocs[s].in_use) {
                        g_heap_allocs[s] = {ptr, pages, true};
                        return ptr;
                    }
                }
                return ptr;
            }
        } else {
            run = 0;
        }
    }
    return nullptr;
}

void kfree(void* ptr) {
    if (ptr == nullptr) return;
    for (size_t s = 0; s < kHeapBlocks; ++s) {
        if (g_heap_allocs[s].in_use && g_heap_allocs[s].ptr == ptr) {
            const uint64_t base = reinterpret_cast<uint64_t>(ptr);
            for (size_t i = 0; i < g_heap_allocs[s].pages; ++i) {
                free_frame(base + i * kPageSize);
            }
            g_heap_allocs[s].in_use = false;
            g_heap_allocs[s].ptr = nullptr;
            g_heap_allocs[s].pages = 0;
            return;
        }
    }
}

} // namespace trist::pmm
