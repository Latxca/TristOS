// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers::serial {

inline constexpr uint16_t kCom1 = 0x3F8;

bool init(uint16_t port = kCom1);
bool is_ready();
void write_char(char c);
void write(const char* s);
bool try_read_char(char& out_c);

} // namespace trist::drivers::serial
