// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::clock {

struct DateTime {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
};

void initialize();
bool set_from_text(const char* text);
void set_from_unix_timestamp(uint64_t unix_seconds);
void update_screen();
const DateTime& now();
uint64_t uptime_ms();

} // namespace trist::clock
