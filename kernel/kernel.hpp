// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist {

namespace fs { struct Volume; }
namespace proc { class ProcessTable; }
namespace processes { struct Table; }
namespace services { struct SecurityState; }
namespace hardware { struct SystemInfo; }

struct AppDescriptor {
    const char* name;
    const char* description;
    void (*entry)();
};

void console_init();
void console_set_color(uint8_t vga_attr);
void console_write(const char* text);
void console_write_line(const char* text);
void console_write_hex(uint64_t value);
void console_write_dec(uint64_t value);
int console_read_line(char* buffer, uint32_t capacity, bool echo = true);
void lock_screen();
void command_prompt();
void settings_app();
void explorer();

// Global kernel state accessors for integrated apps & shell
fs::Volume* active_volume();
proc::ProcessTable* process_table();
processes::Table* service_table();
services::SecurityState* security_state();
const hardware::SystemInfo* system_info();

} // namespace trist
