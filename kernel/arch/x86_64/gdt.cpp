// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "gdt.hpp"

namespace trist::arch::x86_64 {
namespace {

struct GdtPtr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

// 8 qwords:
// 0 (0x00): Null
// 1 (0x08): Kernel Code 64-bit (DPL=0)
// 2 (0x10): Kernel Data (DPL=0)
// 3 (0x18): Reserved / Compat
// 4 (0x20): User Data (DPL=3 -> selector 0x23)
// 5 (0x28): User Code 64-bit (DPL=3 -> selector 0x2B)
// 6..7 (0x30): 64-bit Available TSS (16 bytes)
alignas(16) uint64_t g_gdt[8] = {
    0x0000000000000000ULL, // 0x00 Null
    0x00AF9A000000FFFFULL, // 0x08 Kernel CS
    0x00CF92000000FFFFULL, // 0x10 Kernel DS
    0x0000000000000000ULL, // 0x18 Reserved
    0x00CFF2000000FFFFULL, // 0x20 User DS (0x23)
    0x00AFFA000000FFFFULL, // 0x28 User CS (0x2B)
    0x0000000000000000ULL, // 0x30 TSS low
    0x0000000000000000ULL  // 0x38 TSS high
};

GdtPtr g_gdtr{};

void write_tss_entry(uint64_t base, uint32_t limit) {
    const uint64_t low =
        (static_cast<uint64_t>(limit & 0xFFFFu)) |
        ((base & 0xFFFFFFULL) << 16) |
        (0x89ULL << 40) | // Present=1, DPL=0, Type=0x9 (64-bit TSS available)
        ((static_cast<uint64_t>((limit >> 16) & 0xFu)) << 48) |
        (((base >> 24) & 0xFFULL) << 56);
    const uint64_t high = (base >> 32) & 0xFFFFFFFFULL;
    g_gdt[6] = low;
    g_gdt[7] = high;
}

void reload_gdt_and_segments() {
    g_gdtr.limit = static_cast<uint16_t>(sizeof(g_gdt) - 1);
    g_gdtr.base = reinterpret_cast<uint64_t>(g_gdt);

    asm volatile(
        "lgdt %[gdtr]\n\t"
        "mov %[kdata], %%ax\n\t"
        "mov %%ax, %%ds\n\t"
        "mov %%ax, %%es\n\t"
        "mov %%ax, %%ss\n\t"
        "xor %%ax, %%ax\n\t"
        "mov %%ax, %%fs\n\t"
        "mov %%ax, %%gs\n\t"
        "pushq %[kcode]\n\t"
        "lea 1f(%%rip), %%rax\n\t"
        "pushq %%rax\n\t"
        "lretq\n\t"
        "1:\n\t"
        :
        : [gdtr] "m"(g_gdtr),
          [kdata] "i"(kKernelDataSel),
          [kcode] "i"(kKernelCodeSel)
        : "rax", "memory"
    );
}

} // namespace

void update_tss_descriptor(const TaskStateSegment* tss_ptr) {
    if (tss_ptr == nullptr) {
        return;
    }
    const uint64_t base = reinterpret_cast<uint64_t>(tss_ptr);
    const uint32_t limit = static_cast<uint32_t>(sizeof(TaskStateSegment) - 1);
    write_tss_entry(base, limit);
}

void init_gdt_and_tss(uint64_t initial_rsp0) {
    SwitchConfig cfg{};
    cfg.initial_rsp0 = initial_rsp0;
    cfg.load_tss = false;
    (void)init_task_switch(cfg);

    update_tss_descriptor(&tss());
    reload_gdt_and_segments();
    asm volatile("ltr %0" : : "r"(kTssSel) : "memory");
}

} // namespace trist::arch::x86_64
