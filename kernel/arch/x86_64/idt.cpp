// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "idt.hpp"
#include "task_switch.hpp"
#include "../../api.hpp"
#include "../../clock.hpp"
#include "../../drivers/keyboard.hpp"
#include "../../fs.hpp"
#include "../../fs_io.hpp"
#include "../../kernel.hpp"
#include "../../panic.hpp"
#include "../../vm.hpp"

namespace trist::arch::x86_64 {

extern "C" {
extern uint64_t isr_stub_table[48];
extern void isr_syscall_stub();
extern int32_t trist_exec_user_trampoline(
    uint64_t entry_rip,
    uint64_t user_rsp,
    uint64_t user_cs,
    uint64_t user_ss,
    uint64_t rflags,
    uint64_t* saved_kernel_rsp
);
extern void trist_return_to_kernel_caller(uint64_t saved_kernel_rsp, int32_t exit_code) __attribute__((noreturn));
}

namespace {

struct IdtEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t ist;
    uint8_t type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} __attribute__((packed));

struct IdtPtr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

alignas(16) IdtEntry g_idt[256]{};
IdtPtr g_idtr{};
volatile uint64_t g_ticks = 0;

alignas(16) uint8_t g_user_syscall_kstack[8192]{};
uint64_t g_saved_kernel_rsp = 0;
uint64_t g_saved_kernel_cr3 = 0;
bool g_in_sync_user_exec = false;

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline uint8_t inb(uint16_t port) {
    uint8_t val;
    asm volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

void set_idt_gate(uint8_t vector, uint64_t handler, uint8_t type_attr) {
    g_idt[vector].offset_low = static_cast<uint16_t>(handler & 0xFFFFu);
    g_idt[vector].selector = kKernelCodeSel;
    g_idt[vector].ist = 0;
    g_idt[vector].type_attr = type_attr;
    g_idt[vector].offset_mid = static_cast<uint16_t>((handler >> 16) & 0xFFFFu);
    g_idt[vector].offset_high = static_cast<uint32_t>((handler >> 32) & 0xFFFFFFFFu);
    g_idt[vector].zero = 0;
}

void remap_pic() {
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20); // Master -> vectors 32..39
    outb(0xA1, 0x28); // Slave  -> vectors 40..47
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    // Unmask IRQ0 (PIT timer) and IRQ1 (PS/2 keyboard); mask others
    outb(0x21, 0xFC);
    outb(0xA1, 0xFF);
}

void init_pit_100hz() {
    constexpr uint32_t divisor = 1193182u / 100u; // ~100 Hz (10 ms tick)
    outb(0x43, 0x36);
    outb(0x40, static_cast<uint8_t>(divisor & 0xFFu));
    outb(0x40, static_cast<uint8_t>((divisor >> 8) & 0xFFu));
}

void send_pic_eoi(uint8_t irq) {
    if (irq >= 8) {
        outb(0xA0, 0x20);
    }
    outb(0x20, 0x20);
}

const char* exception_name(uint64_t vec) {
    switch (vec) {
        case 0:  return "Divide Error (#DE)";
        case 1:  return "Debug (#DB)";
        case 2:  return "Non-Maskable Interrupt (NMI)";
        case 3:  return "Breakpoint (#BP)";
        case 4:  return "Overflow (#OF)";
        case 5:  return "Bound Range Exceeded (#BR)";
        case 6:  return "Invalid Opcode (#UD)";
        case 7:  return "Device Not Available (#NM)";
        case 8:  return "Double Fault (#DF)";
        case 10: return "Invalid TSS (#TS)";
        case 11: return "Segment Not Present (#NP)";
        case 12: return "Stack-Segment Fault (#SS)";
        case 13: return "General Protection Fault (#GP)";
        case 14: return "Page Fault (#PF)";
        case 16: return "x87 Floating-Point (#MF)";
        case 17: return "Alignment Check (#AC)";
        case 18: return "Machine Check (#MC)";
        case 19: return "SIMD Floating-Point (#XM)";
        default: return "CPU Exception";
    }
}

bool validate_user_ptr(uint64_t ptr, size_t len, bool write) {
    if (ptr == 0 || len == 0) {
        return false;
    }
    if (trist::vm::is_initialized()) {
        const uint64_t cr3 = trist::vm::current_cr3();
        if (cr3 != trist::vm::kernel_cr3()) {
            return trist::vm::is_user_range_valid(cr3, ptr, len, write);
        }
    }
    return trist::vm::is_user_address(ptr) && ptr < 0x80000000ULL;
}

void handle_syscall(InterruptFrame* frame) {
    // Syscall convention:
    //   rax = syscall number
    //   rdi = arg0, rsi = arg1, rdx = arg2
    //   returns rax = int64_t result
    const uint64_t nr = frame->rax;
    switch (nr) {
        case 1: { // sys_write(const char* buf, size_t len)
            const uint64_t buf_va = frame->rdi;
            const size_t len = static_cast<size_t>(frame->rsi);
            if (len == 0) {
                frame->rax = 0;
                return;
            }
            const size_t capped = (len > 512) ? 512 : len;
            if (!validate_user_ptr(buf_va, capped, false)) {
                frame->rax = static_cast<uint64_t>(-1);
                return;
            }
            char tmp[513];
            const auto* src = reinterpret_cast<const char*>(buf_va);
            for (size_t i = 0; i < capped; ++i) {
                tmp[i] = src[i];
            }
            tmp[capped] = '\0';
            trist::console_write(tmp);
            frame->rax = capped;
            return;
        }
        case 2: { // sys_exit(int32_t code)
            const int32_t code = static_cast<int32_t>(frame->rdi);
            if (g_in_sync_user_exec) {
                g_in_sync_user_exec = false;
                if (g_saved_kernel_cr3 != 0 && trist::vm::is_initialized()) {
                    trist::vm::activate_address_space(g_saved_kernel_cr3);
                }
                trist_return_to_kernel_caller(g_saved_kernel_rsp, code);
            }
            frame->rax = 0;
            return;
        }
        case 3: { // sys_get_datetime(trist::api::DateTime* out)
            const uint64_t out_va = frame->rdi;
            if (!validate_user_ptr(out_va, sizeof(trist::api::DateTime), true)) {
                frame->rax = static_cast<uint64_t>(-1);
                return;
            }
            auto* out = reinterpret_cast<trist::api::DateTime*>(out_va);
            const auto now = trist::clock::now();
            out->year = now.year;
            out->month = now.month;
            out->day = now.day;
            out->hour = now.hour;
            out->minute = now.minute;
            out->second = now.second;
            frame->rax = 0;
            return;
        }
        case 4: { // sys_get_uptime_ms()
            frame->rax = trist::clock::uptime_ms();
            return;
        }
        case 5: { // sys_open(const char* path, uint32_t flags)
            const uint64_t path_va = frame->rdi;
            const uint32_t flags = static_cast<uint32_t>(frame->rsi);
            if (!validate_user_ptr(path_va, 1, false)) {
                frame->rax = static_cast<uint64_t>(-1);
                return;
            }
            char path_buf[trist::fsio::MAX_PATH_LEN]{};
            const auto* upath = reinterpret_cast<const char*>(path_va);
            size_t len = 0;
            while (len + 1 < sizeof(path_buf) && validate_user_ptr(path_va + len, 1, false)) {
                path_buf[len] = upath[len];
                if (path_buf[len] == '\0') break;
                ++len;
            }
            path_buf[sizeof(path_buf) - 1] = '\0';
            trist::fsio::FileHandle fd = trist::fsio::INVALID_HANDLE;
            if (trist::fsio::open(path_buf, flags, fd) != trist::fsio::IoStatus::Ok) {
                frame->rax = static_cast<uint64_t>(-1);
                return;
            }
            frame->rax = static_cast<uint64_t>(fd);
            return;
        }
        case 6: { // sys_read(int32_t fd, void* dst, size_t len)
            const auto fd = static_cast<trist::fsio::FileHandle>(frame->rdi);
            const uint64_t dst_va = frame->rsi;
            const size_t req_len = static_cast<size_t>(frame->rdx);
            const size_t capped = (req_len > 4096) ? 4096 : req_len;
            if (capped == 0) {
                frame->rax = 0;
                return;
            }
            if (!validate_user_ptr(dst_va, capped, true)) {
                frame->rax = static_cast<uint64_t>(-1);
                return;
            }
            size_t out_read = 0;
            const auto st = trist::fsio::read(fd, reinterpret_cast<void*>(dst_va), capped, out_read);
            frame->rax = (st == trist::fsio::IoStatus::Ok || st == trist::fsio::IoStatus::EndOfFile)
                             ? static_cast<uint64_t>(out_read)
                             : static_cast<uint64_t>(-1);
            return;
        }
        case 7: { // sys_close(int32_t fd)
            const auto fd = static_cast<trist::fsio::FileHandle>(frame->rdi);
            frame->rax = (trist::fsio::close(fd) == trist::fsio::IoStatus::Ok) ? 0ULL : static_cast<uint64_t>(-1);
            return;
        }
        case 9: { // sys_yield()
            asm volatile("pause");
            frame->rax = 0;
            return;
        }
        default:
            frame->rax = static_cast<uint64_t>(-38); // ENOSYS
            return;
    }
}

} // namespace

extern "C" void trist_interrupt_dispatch(InterruptFrame* frame) {
    if (frame == nullptr) {
        return;
    }

    const uint64_t vec = frame->vector;

    if (vec == 0x80) {
        handle_syscall(frame);
        return;
    }

    if (vec >= 32 && vec < 48) {
        const uint8_t irq = static_cast<uint8_t>(vec - 32);
        if (irq == 0) {
            ++g_ticks;
        } else if (irq == 1) {
            while (inb(0x64) & 0x01) {
                const uint8_t sc = inb(0x60);
                trist::drivers::keyboard().feed_scancode(sc);
            }
        }
        send_pic_eoi(irq);
        return;
    }

    // CPU Exceptions (0..31)
    const bool from_user = (frame->cs & 0x3ULL) == 3ULL;
    if (from_user && g_in_sync_user_exec) {
        trist::console_write("[user fault] ");
        trist::console_write(exception_name(vec));
        trist::console_write(" at RIP=0x");
        trist::console_write_hex(frame->rip);
        trist::console_write_line(" - terminating user process.");
        g_in_sync_user_exec = false;
        if (g_saved_kernel_cr3 != 0 && trist::vm::is_initialized()) {
            trist::vm::activate_address_space(g_saved_kernel_cr3);
        }
        trist_return_to_kernel_caller(g_saved_kernel_rsp, -128 - static_cast<int32_t>(vec));
    }

    if (vec == 8 || vec == 18) {
        trist::panic::red_screen_of_death(
            vec == 8 ? "DOUBLE_FAULT" : "MACHINE_CHECK",
            exception_name(vec),
            "X86_64_IDT",
            vec == 18,
            frame->rip,
            frame->rsp,
            frame->error_code
        );
    }

    trist::panic::red_screen_of_death(
        "KERNEL_EXCEPTION",
        exception_name(vec),
        "X86_64_IDT",
        false,
        frame->rip,
        frame->rsp,
        frame->error_code
    );
}

void init_interrupts() {
    for (size_t i = 0; i < 48; ++i) {
        set_idt_gate(static_cast<uint8_t>(i), isr_stub_table[i], 0x8E); // Ring 0 interrupt gate
    }
    set_idt_gate(0x80, reinterpret_cast<uint64_t>(isr_syscall_stub), 0xEE); // Ring 3 callable trap/int gate

    remap_pic();
    init_pit_100hz();

    g_idtr.limit = static_cast<uint16_t>(sizeof(g_idt) - 1);
    g_idtr.base = reinterpret_cast<uint64_t>(g_idt);
    asm volatile("lidt %0" : : "m"(g_idtr) : "memory");
    asm volatile("sti");
}

void enable_interrupts() {
    asm volatile("sti");
}

void disable_interrupts() {
    asm volatile("cli");
}

uint64_t timer_ticks() {
    return g_ticks;
}

uint64_t uptime_ms_from_pit() {
    return g_ticks * 10ULL;
}

int32_t run_user_image_sync(uint64_t entry_rip, uint64_t user_rsp, uint64_t cr3_phys) {
    if (entry_rip == 0 || user_rsp == 0) {
        return -1;
    }

    // Use dedicated kernel stack for Ring 3 -> Ring 0 interrupts/syscalls so
    // saved caller registers on the active kernel stack are never overwritten.
    set_kernel_stack_top(reinterpret_cast<uint64_t>(g_user_syscall_kstack + sizeof(g_user_syscall_kstack)));

    g_saved_kernel_cr3 = trist::vm::is_initialized() ? trist::vm::current_cr3() : 0;
    if (cr3_phys != 0 && trist::vm::is_initialized()) {
        trist::vm::activate_address_space(cr3_phys);
    }

    g_in_sync_user_exec = true;
    const int32_t exit_code = trist_exec_user_trampoline(
        entry_rip,
        user_rsp,
        kUserCodeSel,
        kUserDataSel,
        kDefaultUserRflags,
        &g_saved_kernel_rsp
    );
    g_in_sync_user_exec = false;

    if (g_saved_kernel_cr3 != 0 && trist::vm::is_initialized()) {
        trist::vm::activate_address_space(g_saved_kernel_cr3);
    }
    return exit_code;
}

} // namespace trist::arch::x86_64
