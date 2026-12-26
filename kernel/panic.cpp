// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "panic.hpp"

namespace trist::panic {

namespace {

constexpr uintptr_t VGA_TEXT_ADDR = 0xB8000;
constexpr int VGA_COLS = 80;
constexpr int VGA_ROWS = 25;

// VGA color attributes: (bg << 4) | fg
constexpr uint8_t ATTR_YELLOW_SCREEN = 0xE0; // Yellow background (0xE), Black text (0x0)
constexpr uint8_t ATTR_RED_SCREEN    = 0x4F; // Red background (0x4), Bright White text (0xF)

inline uint8_t inb(uint16_t port) {
    uint8_t val;
    asm volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

inline void cli() {
    asm volatile("cli");
}

inline void sti() {
    asm volatile("sti");
}

inline void hlt() {
    asm volatile("hlt");
}

inline void cpu_pause() {
    asm volatile("pause");
}

inline uint64_t read_msr(uint32_t msr) {
    uint32_t low = 0;
    uint32_t high = 0;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
    return (static_cast<uint64_t>(high) << 32) | low;
}

void clear_vga(uint8_t attr) {
    auto* vga = reinterpret_cast<volatile uint16_t*>(VGA_TEXT_ADDR);
    const uint16_t blank = (static_cast<uint16_t>(attr) << 8) | static_cast<uint16_t>(' ');
    for (int i = 0; i < VGA_COLS * VGA_ROWS; ++i) {
        vga[i] = blank;
    }
}

void write_at(int row, int col, const char* str, uint8_t attr) {
    if (!str || row < 0 || row >= VGA_ROWS) {
        return;
    }
    auto* vga = reinterpret_cast<volatile uint16_t*>(VGA_TEXT_ADDR);
    int c = col;
    for (int i = 0; str[i] != '\0' && c < VGA_COLS; ++i, ++c) {
        if (c >= 0) {
            vga[row * VGA_COLS + c] =
                (static_cast<uint16_t>(attr) << 8) | static_cast<uint8_t>(str[i]);
        }
    }
}

void write_hex_at(int row, int col, uint64_t value, uint8_t attr) {
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    const char* digits = "0123456789ABCDEF";
    for (int i = 0; i < 16; ++i) {
        int shift = (15 - i) * 4;
        buf[2 + i] = digits[(value >> shift) & 0xF];
    }
    buf[18] = '\0';
    write_at(row, col, buf, attr);
}

void wait_for_enter_key() {
    // Drain existing scancodes first
    while (inb(0x64) & 0x01) {
        (void)inb(0x60);
    }

    // Wait for Scan Code Set 1 Enter make code (0x1C)
    for (;;) {
        if (inb(0x64) & 0x01) {
            uint8_t sc = inb(0x60);
            if (sc == 0x1C) {
                break;
            }
        }
        cpu_pause();
    }
}

[[noreturn]] void halt_forever() {
    cli();
    for (;;) {
        hlt();
    }
}

} // namespace

void yellow_screen_of_stupidity(
    const char* code,
    const char* message,
    const char* subsystem,
    bool allow_continue
) {
    cli();
    clear_vga(ATTR_YELLOW_SCREEN);

    write_at(1,  2, "============================================================================", ATTR_YELLOW_SCREEN);
    write_at(2,  2, "  TRISTOS - YELLOW SCREEN OF STUPIDITY                                      ", ATTR_YELLOW_SCREEN);
    write_at(3,  2, "============================================================================", ATTR_YELLOW_SCREEN);

    write_at(5,  4, "Something went wrong, but your hardware survived.", ATTR_YELLOW_SCREEN);
    write_at(6,  4, "This looks like a bad instruction, invalid argument, or user/app blunder.", ATTR_YELLOW_SCREEN);

    write_at(9,  4, "SUBSYSTEM :", ATTR_YELLOW_SCREEN);
    write_at(9,  16, subsystem ? subsystem : "UNKNOWN", ATTR_YELLOW_SCREEN);

    write_at(10, 4, "ERROR CODE:", ATTR_YELLOW_SCREEN);
    write_at(10, 16, code ? code : "ERR_STUPID", ATTR_YELLOW_SCREEN);

    write_at(12, 4, "DETAILS   :", ATTR_YELLOW_SCREEN);
    write_at(13, 4, message ? message : "No details provided.", ATTR_YELLOW_SCREEN);

    if (allow_continue) {
        write_at(18, 4, "Press [ENTER] to acknowledge your mistake and attempt recovery...", ATTR_YELLOW_SCREEN);
        wait_for_enter_key();
        sti();
    } else {
        write_at(18, 4, "Recovery disabled for this fault. System halted.", ATTR_YELLOW_SCREEN);
        halt_forever();
    }
}

[[noreturn]] void red_screen_of_death(
    const char* code,
    const char* message,
    const char* subsystem,
    bool hardware_fried,
    uint64_t rip,
    uint64_t rsp,
    uint64_t error_code
) {
    cli();
    clear_vga(ATTR_RED_SCREEN);

    write_at(1,  2, "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!", ATTR_RED_SCREEN);
    write_at(2,  2, "  TRISTOS - RED SCREEN OF THE ANGEL OF COMPUTER DEATH                       ", ATTR_RED_SCREEN);
    write_at(3,  2, "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!", ATTR_RED_SCREEN);

    write_at(5,  4, "CRITICAL SYSTEM / HARDWARE FATALITY DETECTED.", ATTR_RED_SCREEN);
    if (hardware_fried) {
        write_at(6,  4, "STATUS: A component has likely fried (thermal/voltage/overclock damage).", ATTR_RED_SCREEN);
    } else {
        write_at(6,  4, "STATUS: Unrecoverable kernel-level catastrophe.", ATTR_RED_SCREEN);
    }

    write_at(8,  4, "DON'T WASTE A PRAYER TO YOUR GOD NOW. THE ANGEL OF COMPUTER DEATH HAS ARRIVED.", ATTR_RED_SCREEN);

    write_at(11, 4, "SUBSYSTEM :", ATTR_RED_SCREEN);
    write_at(11, 16, subsystem ? subsystem : "HARDWARE", ATTR_RED_SCREEN);

    write_at(12, 4, "STOP CODE :", ATTR_RED_SCREEN);
    write_at(12, 16, code ? code : "ANGEL_OF_DEATH", ATTR_RED_SCREEN);

    write_at(13, 4, "REASON    :", ATTR_RED_SCREEN);
    write_at(14, 4, message ? message : "Catastrophic failure.", ATTR_RED_SCREEN);

    write_at(16, 4, "RIP:", ATTR_RED_SCREEN);
    write_hex_at(16, 9, rip, ATTR_RED_SCREEN);

    write_at(16, 30, "RSP:", ATTR_RED_SCREEN);
    write_hex_at(16, 35, rsp, ATTR_RED_SCREEN);

    write_at(17, 4, "ERR:", ATTR_RED_SCREEN);
    write_hex_at(17, 9, error_code, ATTR_RED_SCREEN);

    write_at(20, 4, "Execution frozen to prevent further silicon damage. Cut power immediately.", ATTR_RED_SCREEN);

    halt_forever();
}

void trigger(Severity severity, const FaultContext& ctx, bool allow_continue) {
    if (severity == Severity::AngelOfComputerDeath) {
        red_screen_of_death(
            ctx.code,
            ctx.message,
            ctx.subsystem,
            ctx.hardware_fried,
            ctx.rip,
            ctx.rsp,
            ctx.error_code
        );
    }

    yellow_screen_of_stupidity(
        ctx.code,
        ctx.message,
        ctx.subsystem,
        allow_continue
    );
}

void check_hardware_health() {
    // IA32_THERM_STATUS (MSR 0x19C): Bit 0 = Thermal Status, Bit 2 = PROCHOT#, Bit 4 = Critical Temp
    // Note: Only safe to read if CPUID thermal sensor leaf is supported; guard with CPUID first.
    uint32_t eax = 1, ebx = 0, ecx = 0, edx = 0;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1));

    // Check Machine Check Architecture (EDX bit 14) & ACPI/Thermal (EDX bit 22)
    bool has_mce = (edx & (1u << 14)) != 0;
    bool has_tm  = (edx & (1u << 22)) != 0;

    if (has_tm) {
        uint32_t therm_eax = 0, therm_ebx = 0, therm_ecx = 0, therm_edx = 0;
        asm volatile("cpuid" : "=a"(therm_eax), "=b"(therm_ebx), "=c"(therm_ecx), "=d"(therm_edx) : "a"(6));
        if (therm_eax & 0x1) {
            uint64_t therm_status = read_msr(0x19C);
            bool critical_temp = (therm_status & (1ULL << 4)) != 0;
            if (critical_temp) {
                red_screen_of_death(
                    "THERMAL_CRITICAL_OVERCLOCK",
                    "CPU critical temperature threshold exceeded! Silicon damage imminent.",
                    "CPU_THERMAL",
                    true
                );
            }
        }
    }

    if (has_mce) {
        // MCG_STATUS (MSR 0x17A): Bit 2 = MCIP (Machine Check In Progress)
        uint64_t mcg_status = read_msr(0x17A);
        if (mcg_status & (1ULL << 2)) {
            red_screen_of_death(
                "MACHINE_CHECK_EXCEPTION",
                "Hardware Machine Check in progress - bus, cache, or overclocked core failure.",
                "CPU_MCA",
                true,
                0,
                0,
                mcg_status
            );
        }
    }
}

} // namespace trist::panic
