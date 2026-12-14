// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::arch::x86_64 {

struct InterruptFrame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
} __attribute__((packed));

void init_interrupts();
void enable_interrupts();
void disable_interrupts();
uint64_t timer_ticks();
uint64_t uptime_ms_from_pit();

// Kernel-to-user synchronous run wrapper for Ring 3 .texe processes
// Saves kernel return context so sys_exit(code) or user fault returns cleanly to the shell.
int32_t run_user_image_sync(uint64_t entry_rip, uint64_t user_rsp, uint64_t cr3_phys);

} // namespace trist::arch::x86_64
