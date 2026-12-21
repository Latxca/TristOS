// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "cmdhost.hpp"
#include "clock.hpp"
#include "drivers/fb_console.hpp"
#include "kernel.hpp"
#include "services.hpp"
#include "settings.hpp"
#include "shell.hpp"
#include "version.hpp"

namespace trist::cmdhost {
namespace {

HostStatus g_status{};
char g_history[kMaxHistory][kMaxHistoryLine]{};
size_t g_history_count = 0;
bool g_restart_requested = false;

char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower(a[i]) != to_lower(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

void copy_text(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

void run_single_command_args(const invoker::InvokeArgs* args, uint32_t start_idx) {
    if (!args || start_idx >= args->argc) return;
    char cmdline[shell::kMaxLineLen]{};
    size_t pos = 0;
    for (uint32_t i = start_idx; i < args->argc; ++i) {
        const char* part = args->argv[i];
        if (!part) continue;
        if (i > start_idx && pos + 1 < sizeof(cmdline)) cmdline[pos++] = ' ';
        for (size_t k = 0; part[k] != '\0' && pos + 1 < sizeof(cmdline); ++k) {
            cmdline[pos++] = part[k];
        }
    }
    cmdline[pos] = '\0';
    if (cmdline[0] != '\0') {
        (void)shell::execute_line(cmdline, nullptr);
    }
}

} // namespace

void init() {
    if (g_status.initialized) return;
    g_status = HostStatus{};
    g_status.initialized = true;
    g_status.host_running = true;
    g_status.tristcmd_active = false;
    g_status.auto_uphold = true;
    g_status.restarts = 0;
    g_status.commands_executed = 0;
    g_status.session_start_ms = clock::uptime_ms();
    g_status.last_tick_ms = g_status.session_start_ms;
    copy_text(g_status.title, sizeof(g_status.title), "cmdhost.texe - TristOS Console Host (tristcmd.texe)");
    copy_text(g_status.host_shell, sizeof(g_status.host_shell), "tristcmd.texe");
    g_history_count = 0;
    g_restart_requested = false;
}

const HostStatus& status() {
    if (!g_status.initialized) init();
    return g_status;
}

void set_auto_uphold(bool enabled) {
    if (!g_status.initialized) init();
    g_status.auto_uphold = enabled;
}

void set_title(const char* title) {
    if (!g_status.initialized) init();
    if (title && title[0] != '\0') {
        copy_text(g_status.title, sizeof(g_status.title), title);
    }
}

void request_restart() {
    g_restart_requested = true;
}

void record_command(const char* line) {
    if (!g_status.initialized) init();
    if (!line || line[0] == '\0') return;
    ++g_status.commands_executed;
    if (g_history_count < kMaxHistory) {
        copy_text(g_history[g_history_count++], kMaxHistoryLine, line);
    } else {
        for (size_t i = 1; i < kMaxHistory; ++i) {
            copy_text(g_history[i - 1], kMaxHistoryLine, g_history[i]);
        }
        copy_text(g_history[kMaxHistory - 1], kMaxHistoryLine, line);
    }
}

size_t history_count() {
    return g_history_count;
}

const char* history_entry(size_t index) {
    return (index < g_history_count) ? g_history[index] : nullptr;
}

void clear_history() {
    g_history_count = 0;
}

int32_t run_tristcmd_app(const invoker::InvokeArgs* args) {
    if (!g_status.initialized) init();

    // Support one-shot execution: tristcmd.texe /c <command...> or -c <command...>
    if (args != nullptr && args->argc >= 3 && args->argv[1] != nullptr &&
        (eq_ci(args->argv[1], "/c") || eq_ci(args->argv[1], "-c"))) {
        run_single_command_args(args, 2);
        return 0;
    }

    g_status.tristcmd_active = true;
    shell::run();
    g_status.tristcmd_active = false;
    return 0;
}

int32_t run_cmdhost_app(const invoker::InvokeArgs* args) {
    if (!g_status.initialized) init();

    if (args != nullptr && args->argc >= 2 && args->argv[1] != nullptr) {
        if (eq_ci(args->argv[1], "status")) {
            show_status();
            return 0;
        }
        if (eq_ci(args->argv[1], "/c") || eq_ci(args->argv[1], "-c")) {
            run_single_command_args(args, 2);
            return 0;
        }
    }

    // Reapply Section 508 console color/contrast before hosting tristcmd.texe
    console_set_color(get_settings().vga_attr);
    g_status.host_running = true;

    for (;;) {
        g_restart_requested = false;
        console_write("[cmdhost.texe] Upholding ");
        console_write(g_status.host_shell);
        console_write(" (");
        console_write(drivers::fb_console::is_active() ? "UEFI GOP Console" : "VGA 80x25 Console");
        console_write(", v");
        console_write(version::kVersion);
        console_write_line(")");

        (void)run_tristcmd_app(nullptr);

        if (g_restart_requested && g_status.auto_uphold) {
            ++g_status.restarts;
            services::log_event("cmdhost", services::EventSeverity::Info,
                                "Restarted and upheld tristcmd.texe session");
            continue;
        }
        break;
    }

    return 0;
}

void daemon_tick(uint64_t now_ms) {
    if (!g_status.initialized) init();
    g_status.last_tick_ms = now_ms;
    g_status.host_running = true;
}

void show_status() {
    if (!g_status.initialized) init();
    console_write_line("+---------------- cmdhost.texe (Console Host) ----------------+");
    console_write("  Title:             ");
    console_write_line(g_status.title);
    console_write("  Hosted Shell:      ");
    console_write(g_status.host_shell);
    console_write_line(g_status.tristcmd_active ? " [ACTIVE]" : " [STANDBY]");
    console_write("  Auto-Uphold:       ");
    console_write_line(g_status.auto_uphold ? "ENABLED" : "DISABLED");
    console_write("  Surface:           ");
    console_write_line(drivers::fb_console::is_active() ? "UEFI GOP Graphics Console" : "VGA Text 80x25");
    console_write("  Commands Executed: ");
    console_write_dec(g_status.commands_executed);
    console_write("  History=");
    console_write_dec(g_history_count);
    console_write("/");
    console_write_dec(kMaxHistory);
    console_write("  Restarts=");
    console_write_dec(g_status.restarts);
    console_write_line("");
}

} // namespace trist::cmdhost
