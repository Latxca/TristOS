// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "invoker.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::cmdhost {

inline constexpr size_t kMaxHistory = 32;
inline constexpr size_t kMaxHistoryLine = 160;

struct HostStatus {
    bool initialized;
    bool host_running;
    bool tristcmd_active;
    bool auto_uphold;
    uint32_t restarts;
    uint64_t commands_executed;
    uint64_t session_start_ms;
    uint64_t last_tick_ms;
    char title[64];
    char host_shell[24];
};

void init();
const HostStatus& status();
void set_auto_uphold(bool enabled);
void set_title(const char* title);
void request_restart();

void record_command(const char* line);
size_t history_count();
const char* history_entry(size_t index);
void clear_history();

// Runs tristcmd.texe under cmdhost.texe supervision
int32_t run_cmdhost_app(const invoker::InvokeArgs* args);
int32_t run_tristcmd_app(const invoker::InvokeArgs* args);
void daemon_tick(uint64_t now_ms);
void show_status();

} // namespace trist::cmdhost
