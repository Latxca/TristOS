// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::processes {

inline constexpr size_t kMaxProcesses = 40;

enum class ServiceState : uint8_t {
    Stopped = 0,
    Running,
    Paused
};

using ServiceTickFn = void (*)(uint64_t now_ms);

struct Process {
    uint32_t pid;
    const char* name;
    const char* description;
    bool background;
    bool protected_process;
    ServiceState state;
    uint64_t tick_count;
    uint32_t interval_ms;
    uint64_t last_tick_ms;
    ServiceTickFn on_tick;
};

struct Table {
    Process entries[kMaxProcesses];
    uint32_t count;
};

void initialize(Table* table);
void tick_all(Table* table, uint64_t now_ms);
Process* find_service(Table* table, const char* name);
bool start_service(Table* table, const char* name);
bool stop_service(Table* table, const char* name);
bool restart_service(Table* table, const char* name);
uint32_t running_count(const Table* table);
const char* state_name(ServiceState st);
void show_background(const Table* table);

} // namespace trist::processes
