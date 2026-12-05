#pragma once

#include <cstddef>
#include <cstdint>

namespace Trist::shell {

inline constexpr size_t kMaxLineLen = 128;
inline constexpr size_t kMaxArgs = 8;

struct CommandContext {
    void (*write)(const char* text) = nullptr;
    void (*write_line)(const char* text) = nullptr;
    int (*read_line)(char* buffer, uint32_t capacity, bool echo) = nullptr;
    void (*tick)() = nullptr;
    bool (*invoke_texe)(const char* target, uint32_t argc, const char* const* argv, int32_t* out_exit_code) = nullptr;
    void (*on_explorer)() = nullptr;
    void (*on_settings)() = nullptr;
    void (*on_password)() = nullptr;
    void (*on_taskmgr)() = nullptr;
    void (*on_defender)() = nullptr;
    void (*on_firewall)() = nullptr;
    void (*on_version)() = nullptr;
    void (*on_version)() = nullptr;
    void (*on_license)() = nullptr;
};

void init(const CommandContext& ctx);
void run();
bool execute_line(const char* raw_line, bool* out_should_exit = nullptr);

} // namespace Trist::shell
