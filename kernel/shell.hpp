// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#pragma once

#include "fs.hpp"
#include <cstddef>
#include <cstdint>

namespace trist::shell {

inline constexpr size_t kMaxLineLen = 160;
inline constexpr size_t kMaxArgs = 12;
inline constexpr size_t kMaxEnvVars = 24;
inline constexpr size_t kMaxEnvKeyLen = 32;
inline constexpr size_t kMaxEnvValLen = 96;

struct CommandContext {
    fs::Volume* volume = nullptr;
    const char* active_username = "Administrator";
    const char* hostname = "TRISTOS-PC";

    void (*write)(const char* text) = nullptr;
    void (*write_line)(const char* text) = nullptr;
    int (*read_line)(char* buffer, uint32_t capacity, bool echo) = nullptr;
    void (*clear_screen)() = nullptr;
    void (*set_color)(uint8_t vga_attr) = nullptr;
    void (*wait_any_key)() = nullptr;
    void (*tick)() = nullptr;
    void (*power_off)() = nullptr;

    bool (*invoke_texe)(const char* target, uint32_t argc, const char* const* argv, int32_t* out_exit_code) = nullptr;
    void (*on_explorer)() = nullptr;
    void (*on_settings)() = nullptr;
    void (*on_password)() = nullptr;
    void (*on_taskmgr)() = nullptr;
    void (*on_defender)() = nullptr;
    void (*on_firewall)() = nullptr;
    void (*on_version)() = nullptr;
    void (*on_license)() = nullptr;
};

void init(const CommandContext& ctx);
void run();
bool execute_line(const char* raw_line, bool* out_should_exit = nullptr);

} // namespace trist::shell
