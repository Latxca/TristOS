// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "clock.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/fb_console.hpp"

namespace trist::clock {

static DateTime current;
static volatile uint16_t* const video = reinterpret_cast<volatile uint16_t*>(0xb8000);

static uint8_t read_cmos(uint8_t address) {
    asm volatile("outb %0, %1" : : "a"(address), "Nd"(static_cast<uint16_t>(0x70)));
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(static_cast<uint16_t>(0x71)));
    return value;
}

static void write_cmos(uint8_t address, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(static_cast<uint8_t>(0x80 | address)), "Nd"(static_cast<uint16_t>(0x70)));
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(static_cast<uint16_t>(0x71)));
}

static uint8_t bcd_to_binary(uint8_t value) {
    return static_cast<uint8_t>((value & 0x0f) + ((value >> 4) * 10));
}

static uint8_t binary_to_bcd(uint8_t value) {
    return static_cast<uint8_t>(((value / 10) << 4) | (value % 10));
}

static bool two_digits(const char* text, uint32_t offset, uint8_t* value) {
    if (text[offset] < '0' || text[offset] > '9' || text[offset + 1] < '0' || text[offset + 1] > '9') return false;
    *value = static_cast<uint8_t>((text[offset] - '0') * 10 + text[offset + 1] - '0');
    return true;
}

static void read_rtc() {
    const uint8_t reg_b = read_cmos(0x0B);
    const bool is_bcd = (reg_b & 0x04u) == 0;
    auto conv = [is_bcd](uint8_t raw) -> uint8_t {
        return is_bcd ? bcd_to_binary(raw) : raw;
    };

    current.year = static_cast<uint16_t>(2000 + conv(read_cmos(0x09)));
    current.second = conv(read_cmos(0x00));
    current.minute = conv(read_cmos(0x02));
    current.hour = conv(read_cmos(0x04));
    current.day = conv(read_cmos(0x07));
    current.month = conv(read_cmos(0x08));
}

static uint8_t digit(uint8_t value, uint8_t place) {
    return static_cast<uint8_t>((value / place) % 10);
}

static uint16_t cell(char value) {
    return static_cast<uint16_t>(0x1f00 | static_cast<uint8_t>(value));
}

void initialize() {
    read_rtc();
    update_screen();
}

bool set_from_text(const char* text) {
    DateTime requested{};
    uint8_t yr2 = 0;
    if (!two_digits(text, 0, &requested.hour) || text[2] != ':' ||
        !two_digits(text, 3, &requested.minute) || text[5] != ':' ||
        !two_digits(text, 6, &requested.second) || text[8] != ' ' ||
        !two_digits(text, 9, &requested.day) || text[11] != '/' ||
        !two_digits(text, 12, &requested.month) || text[14] != '/' ||
        !two_digits(text, 15, &yr2)) return false;
    if (requested.hour > 23 || requested.minute > 59 || requested.second > 59 ||
        requested.day == 0 || requested.day > 31 || requested.month == 0 || requested.month > 12) return false;
    write_cmos(0x00, binary_to_bcd(requested.second));
    write_cmos(0x02, binary_to_bcd(requested.minute));
    write_cmos(0x04, binary_to_bcd(requested.hour));
    write_cmos(0x07, binary_to_bcd(requested.day));
    write_cmos(0x08, binary_to_bcd(requested.month));
    write_cmos(0x09, binary_to_bcd(yr2));
    requested.year = static_cast<uint16_t>(2000 + yr2);
    current = requested;
    update_screen();
    return true;
}

void set_from_unix_timestamp(uint64_t unix_seconds) {
    uint64_t days = unix_seconds / 86400ULL;
    const uint64_t rem = unix_seconds % 86400ULL;
    const uint8_t hh = static_cast<uint8_t>(rem / 3600ULL);
    const uint8_t mm = static_cast<uint8_t>((rem % 3600ULL) / 60ULL);
    const uint8_t ss = static_cast<uint8_t>(rem % 60ULL);

    uint16_t year = 1970;
    for (;;) {
        const bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
        const uint64_t ydays = leap ? 366ULL : 365ULL;
        if (days < ydays) break;
        days -= ydays;
        ++year;
    }

    static constexpr uint8_t kMonthDays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    const bool leap = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
    uint8_t month = 1;
    for (uint8_t m = 0; m < 12; ++m) {
        uint8_t md = kMonthDays[m];
        if (m == 1 && leap) md = 29;
        if (days < md) break;
        days -= md;
        ++month;
    }
    const uint8_t day = static_cast<uint8_t>(days + 1);

    current.year = year;
    current.month = month;
    current.day = day;
    current.hour = hh;
    current.minute = mm;
    current.second = ss;

    if (year >= 2000 && year <= 2099) {
        write_cmos(0x00, binary_to_bcd(ss));
        write_cmos(0x02, binary_to_bcd(mm));
        write_cmos(0x04, binary_to_bcd(hh));
        write_cmos(0x07, binary_to_bcd(day));
        write_cmos(0x08, binary_to_bcd(month));
        write_cmos(0x09, binary_to_bcd(static_cast<uint8_t>(year - 2000)));
    }
    update_screen();
}

void update_screen() {
    read_rtc();
    const char* label = "CLK ";
    if (drivers::fb_console::is_active()) {
        const uint32_t row = 24;
        const uint32_t base = 68;
        const uint8_t attr = 0x1F;
        for (uint32_t i = 0; label[i] != 0; ++i) drivers::fb_console::put_cell(base + i, row, label[i], attr);
        drivers::fb_console::put_cell(base + 4, row, static_cast<char>('0' + digit(current.hour, 10)), attr);
        drivers::fb_console::put_cell(base + 5, row, static_cast<char>('0' + digit(current.hour, 1)), attr);
        drivers::fb_console::put_cell(base + 6, row, ':', attr);
        drivers::fb_console::put_cell(base + 7, row, static_cast<char>('0' + digit(current.minute, 10)), attr);
        drivers::fb_console::put_cell(base + 8, row, static_cast<char>('0' + digit(current.minute, 1)), attr);
        drivers::fb_console::put_cell(base + 9, row, ':', attr);
        drivers::fb_console::put_cell(base + 10, row, static_cast<char>('0' + digit(current.second, 10)), attr);
        drivers::fb_console::put_cell(base + 11, row, static_cast<char>('0' + digit(current.second, 1)), attr);
        return;
    }
    for (uint32_t i = 0; label[i] != 0; ++i) video[68 + i] = cell(label[i]);
    video[73] = cell(static_cast<char>('0' + digit(current.hour, 10)));
    video[74] = cell(static_cast<char>('0' + digit(current.hour, 1)));
    video[75] = cell(':');
    video[76] = cell(static_cast<char>('0' + digit(current.minute, 10)));
    video[77] = cell(static_cast<char>('0' + digit(current.minute, 1)));
    video[78] = cell(':');
    video[79] = cell(static_cast<char>('0' + digit(current.second, 10)));
}

const DateTime& now() {
    read_rtc();
    return current;
}

uint64_t uptime_ms() {
    return trist::arch::x86_64::uptime_ms_from_pit();
}

} // namespace trist::clock
