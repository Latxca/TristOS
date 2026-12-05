#include "shell.hpp"

namespace Trist::shell {

namespace {

CommandContext g_ctx{};

void out(const char* s) {
    if (g_ctx.write && s) {
        g_ctx.write(s);
    }
}

void out_line(const char* s) {
    if (g_ctx.write_line && s) {
        g_ctx.write_line(s);
    } else if (g_ctx.write && s) {
        g_ctx.write(s);
        g_ctx.write("\n");
    }
}

bool str_eq(const char* a, const char* b) {
    if (!a || !b) {
        return false;
    }
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

bool starts_with(const char* str, const char* prefix) {
    if (!str || !prefix) {
        return false;
    }
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (str[i] != prefix[i]) {
            return false;
        }
        ++i;
    }
    return true;
}

size_t parse_args(char* line, const char* argv[kMaxArgs]) {
    size_t argc = 0;
    size_t i = 0;

    while (line[i] != '\0' && argc < kMaxArgs) {
        while (line[i] == ' ' || line[i] == '\t') {
            ++i;
        }
        if (line[i] == '\0') {
            break;
        }

        argv[argc++] = &line[i];

        while (line[i] != '\0' && line[i] != ' ' && line[i] != '\t') {
            ++i;
        }
        if (line[i] != '\0') {
            line[i] = '\0';
            ++i;
        }
    }

    return argc;
}

void invoke_app(const char* target, size_t argc = 0, const char* const* argv = nullptr) {
    if (!g_ctx.invoke_texe) {
        out_line("invoker: not connected");
        return;
    }

    int32_t exit_code = 0;
    const char* default_argv[1] = {target};
    const uint32_t final_argc = (argc > 0 && argv) ? static_cast<uint32_t>(argc) : 1u;
    const char* const* final_argv = (argc > 0 && argv) ? argv : default_argv;

    if (!g_ctx.invoke_texe(target, final_argc, final_argv, &exit_code)) {
        out("failed to invoke: ");
        out_line(target);
        return;
    }

    if (exit_code != 0) {
        out("exited with non-zero code: ");
        out_line(target);
    }
}

void print_help() {
    out_line("Available commands:");
    out_line("  help              Show this command list");
    out_line("  run <app.texe>    Invoke a .texe application or service");
    out_line("  echo <text>       Print text to the console");
    out_line("  clear             Clear the terminal screen");
    out_line("  explorer          Open TristOS file explorer");
    out_line("  settings          Open system settings");
    out_line("  password          Change user password");
    out_line("  taskmgr           Show system info and background processes");
    out_line("  defender          Run security scan status");
    out_line("  firewall          Show firewall status");
    out_line("  calc / browser / photos / videos");
    out_line("  ver / exit");
}

} // namespace

void init(const CommandContext& ctx) {
    g_ctx = ctx;
}

bool execute_line(const char* raw_line, bool* out_should_exit) {
    if (out_should_exit) {
        *out_should_exit = false;
    }
    if (!raw_line) {
        return false;
    }

    char scratch[kMaxLineLen];
    size_t idx = 0;
    while (raw_line[idx] != '\0' && idx + 1 < kMaxLineLen) {
        scratch[idx] = raw_line[idx];
        ++idx;
    }
    scratch[idx] = '\0';

    const char* argv[kMaxArgs]{};
    const size_t argc = parse_args(scratch, argv);
    if (argc == 0) {
        return true;
    }

    const char* cmd = argv[0];

    if (str_eq(cmd, "help")) {
        print_help();
    } else if (str_eq(cmd, "run")) {
        if (argc < 2) {
            out_line("usage: run <name-or-path.texe> [args...]");
        } else {
            invoke_app(argv[1], argc - 1, &argv[1]);
        }
    } else if (str_eq(cmd, "echo")) {
        if (starts_with(raw_line, "echo ")) {
            out_line(raw_line + 5);
        } else {
            out_line("");
        }
    } else if (str_eq(cmd, "clear")) {
        out("\x1b[2J\x1b[H");
    } else if (str_eq(cmd, "explorer") || str_eq(cmd, "dir")) {
        if (g_ctx.on_explorer) g_ctx.on_explorer();
        else invoke_app("/System/tristexplorer.texe");
    } else if (str_eq(cmd, "settings")) {
        if (g_ctx.on_settings) g_ctx.on_settings();
        else invoke_app("/System/settings.texe");
    } else if (str_eq(cmd, "password")) {
        if (g_ctx.on_password) g_ctx.on_password();
    } else if (str_eq(cmd, "taskmgr")) {
        if (g_ctx.on_taskmgr) g_ctx.on_taskmgr();
    } else if (str_eq(cmd, "defender")) {
        if (g_ctx.on_defender) g_ctx.on_defender();
    } else if (str_eq(cmd, "firewall")) {
        if (g_ctx.on_firewall) g_ctx.on_firewall();
    } else if (str_eq(cmd, "calc")) {
        invoke_app("calculator.texe");
    } else if (str_eq(cmd, "browser")) {
        invoke_app("webbrowser.texe");
    } else if (str_eq(cmd, "photos")) {
        invoke_app("photos.texe");
    } else if (str_eq(cmd, "videos")) {
        invoke_app("videos.texe");
    } else if (str_eq(cmd, "ver")) {
        if (g_ctx.on_version) g_ctx.on_version();
        else out_line("TristOS x64 (tristcmd)");
    } else if (str_eq(cmd, "exit")) {
        if (out_should_exit) {
            *out_should_exit = true;
        }
    } else {
        out("Command not found: ");
        out_line(cmd);
    }

    return true;
}

void run() {
    out_line("TristOS Command Prompt (tristcmd) - type 'help' for commands");
    char line[kMaxLineLen];

    for (;;) {
        if (g_ctx.tick) {
            g_ctx.tick();
        }
        out("T:\\> ");

        if (!g_ctx.read_line) {
            out_line("console input unavailable");
            return;
        }

        const int read_status = g_ctx.read_line(line, static_cast<uint32_t>(sizeof(line)), true);
        if (read_status < 0) {
            out_line("input read error");
            continue;
        }

        bool should_exit = false;
        execute_line(line, &should_exit);
        if (should_exit) {
            out_line("Exiting tristcmd.");
            return;
            
            void (*on_version)() = nullptr;
    void (*on_license)() = nullptr;
        }
    }
}

} // namespace Trist::shell
