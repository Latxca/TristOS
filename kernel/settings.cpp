// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "settings.hpp"
#include "clock.hpp"
#include "devices.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "store_ota.hpp"
#include "version.hpp"

namespace trist {

namespace {

SystemSettings g_settings{};

bool str_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (*a != *b) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

void copy_str(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < dst_cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

bool parse_hex_byte(const char* s, uint8_t* out) {
    if (!s || !s[0] || !out) return false;
    uint8_t val = 0;
    for (int i = 0; i < 2 && s[i] != '\0'; ++i) {
        char c = s[i];
        uint8_t nib = 0;
        if (c >= '0' && c <= '9') nib = static_cast<uint8_t>(c - '0');
        else if (c >= 'a' && c <= 'f') nib = static_cast<uint8_t>(10 + (c - 'a'));
        else if (c >= 'A' && c <= 'F') nib = static_cast<uint8_t>(10 + (c - 'A'));
        else return false;
        val = static_cast<uint8_t>((val << 4) | nib);
    }
    *out = val;
    return true;
}

void print_bool(bool v) {
    console_write_line(v ? "ON" : "OFF");
}

void display_menu() {
    for (;;) {
        console_write_line("");
        console_write_line("--- Display & Console Settings ---");
        console_write("  Current VGA attribute: 0x");
        console_write_hex(g_settings.vga_attr);
        console_write_line("");
        console_write("  Command prompt: ");
        console_write_line(g_settings.prompt_prefix);
        console_write_line("  1 - Classic NT/DOS Gray on Black (0x07)");
        console_write_line("  2 - Green on Black Terminal (0x0A)");
        console_write_line("  3 - Amber on Black Terminal (0x0E)");
        console_write_line("  4 - White on Blue (0x1F)");
        console_write_line("  5 - Set custom 2-hex-digit VGA attribute (e.g. 0f)");
        console_write_line("  6 - Set command prompt prefix");
        console_write_line("  0 - Back");
        console_write("display> ");

        char line[32];
        console_read_line(line, sizeof(line), true);

        if (str_eq(line, "0")) {
            return;
        } else if (str_eq(line, "1")) {
            g_settings.vga_attr = 0x07;
            console_set_color(g_settings.vga_attr);
        } else if (str_eq(line, "2")) {
            g_settings.vga_attr = 0x0A;
            console_set_color(g_settings.vga_attr);
        } else if (str_eq(line, "3")) {
            g_settings.vga_attr = 0x0E;
            console_set_color(g_settings.vga_attr);
        } else if (str_eq(line, "4")) {
            g_settings.vga_attr = 0x1F;
            console_set_color(g_settings.vga_attr);
        } else if (str_eq(line, "5")) {
            console_write("Enter hex byte (00-ff): ");
            char hex_in[16];
            console_read_line(hex_in, sizeof(hex_in), true);
            uint8_t attr = 0;
            if (parse_hex_byte(hex_in, &attr)) {
                g_settings.vga_attr = attr;
                console_set_color(g_settings.vga_attr);
                console_write_line("Color updated.");
            } else {
                console_write_line("Invalid hex attribute.");
            }
        } else if (str_eq(line, "6")) {
            console_write("New prompt prefix: ");
            char p_in[16];
            console_read_line(p_in, sizeof(p_in), true);
            if (p_in[0] != '\0') {
                copy_str(g_settings.prompt_prefix, sizeof(g_settings.prompt_prefix), p_in);
                console_write_line("Prompt prefix updated.");
            }
        } else {
            console_write_line("Unknown option.");
        }
    }
}

void time_menu() {
    for (;;) {
        console_write_line("");
        console_write_line("--- Date & Time Settings ---");
        clock::update_screen();
        console_write("  Auto clock sync: ");
        print_bool(g_settings.auto_sync_clock);
        console_write_line("  1 - Toggle auto clock sync");
        console_write_line("  2 - Re-initialize RTC / clock");
        console_write_line("  3 - Refresh live clock display");
        console_write_line("  0 - Back");
        console_write("time> ");

        char line[16];
        console_read_line(line, sizeof(line), true);

        if (str_eq(line, "0")) {
            return;
        } else if (str_eq(line, "1")) {
            g_settings.auto_sync_clock = !g_settings.auto_sync_clock;
            console_write("Auto clock sync is now ");
            print_bool(g_settings.auto_sync_clock);
        } else if (str_eq(line, "2")) {
            clock::initialize();
            console_write_line("RTC re-initialized.");
        } else if (str_eq(line, "3")) {
            clock::update_screen();
            console_write_line("Clock updated.");
        } else {
            console_write_line("Unknown option.");
        }
    }
}

void security_settings_menu() {
    for (;;) {
        console_write_line("");
        console_write_line("--- Security & Policy Settings ---");
        console_write("  Strict Secure Boot image check: ");
        print_bool(g_settings.secure_boot_strict);
        console_write("  Firewall policy: ");
        print_bool(g_settings.firewall_enabled);
        console_write("  Defender real-time check: ");
        print_bool(g_settings.defender_realtime);
        console_write("  Network Safety (Anti-DDoS/Worm): ");
        print_bool(net::safety_status().enabled);
        console_write_line("  1 - Toggle Strict Secure Boot image check");
        console_write_line("  2 - Toggle Firewall policy");
        console_write_line("  3 - Toggle Defender real-time check");
        console_write_line("  4 - Toggle camera cutoff");
        console_write_line("  5 - Toggle microphone cutoff");
        console_write_line("  6 - Toggle Network Safety auto-disconnect");
        console_write_line("  7 - Reconnect NIC after safety disconnect");
        console_write_line("  0 - Back");
        console_write("security> ");

        char line[16];
        console_read_line(line, sizeof(line), true);

        if (str_eq(line, "0")) {
            return;
        } else if (str_eq(line, "1")) {
            g_settings.secure_boot_strict = !g_settings.secure_boot_strict;
        } else if (str_eq(line, "2")) {
            g_settings.firewall_enabled = !g_settings.firewall_enabled;
        } else if (str_eq(line, "3")) {
            g_settings.defender_realtime = !g_settings.defender_realtime;
        } else if (str_eq(line, "4")) {
            g_settings.camera_cutoff = !g_settings.camera_cutoff;
            devices::set_camera_cutoff(g_settings.camera_cutoff);
        } else if (str_eq(line, "5")) {
            g_settings.microphone_cutoff = !g_settings.microphone_cutoff;
            devices::set_microphone_cutoff(g_settings.microphone_cutoff);
        } else if (str_eq(line, "6")) {
            net::set_safety_enabled(!net::safety_status().enabled);
        } else if (str_eq(line, "7")) {
            console_write_line(net::reconnect_after_safety() ? "NIC reconnected." : "Safety lockout cleared.");
        } else {
            console_write_line("Unknown option.");
        }
    }
}

void about_system_menu() {
    console_write_line("");
    console_write_line("--- About TristOS ---");
    console_write("  Version: ");
    console_write_line(version::kVersion);
    console_write("  License: ");
    console_write_line(version::kLicenseShort);
    console_write("  ");
    console_write_line(version::kCopyright);
    console_write("  Hostname: ");
    console_write_line(g_settings.hostname);
    console_write_line("  Architecture: x86_64 freestanding (BIOS + UEFI)");
    console_write_line("  Executable Format: .texe v1");
}

} // namespace

SystemSettings& get_settings() {
    return g_settings;
}

void settings_init() {
    g_settings = SystemSettings{};
}

void settings_show_summary() {
    console_write("settings.texe [");
    console_write(g_settings.hostname);
    console_write("] vga=0x");
    console_write_hex(g_settings.vga_attr);
    console_write(" sb_strict=");
    console_write(g_settings.secure_boot_strict ? "1" : "0");
    console_write(" fw=");
    console_write(g_settings.firewall_enabled ? "1" : "0");
    console_write_line("");
}

void settings_app() {
    for (;;) {
        console_write_line("");
        console_write_line("==========================================");
        console_write_line("  settings.texe - TristOS System Settings");
        console_write_line("==========================================");
        console_write_line("  1 - Display & Console (VGA colors, prompt)");
        console_write_line("  2 - Date & Time (RTC, sync policy)");
        console_write_line("  3 - Security & Policy (Secure Boot, firewall)");
        console_write_line("  4 - About TristOS & System Info");
        console_write_line("  5 - Trist Store & OTA Update Servers");
        console_write_line("  6 - Reset settings to defaults");
        console_write_line("  0 - Exit Settings");
        console_write("settings> ");

        char line[16];
        console_read_line(line, sizeof(line), true);

        if (str_eq(line, "0")) {
            console_write_line("Exiting Settings.");
            return;
        } else if (str_eq(line, "1")) {
            display_menu();
        } else if (str_eq(line, "2")) {
            time_menu();
        } else if (str_eq(line, "3")) {
            security_settings_menu();
        } else if (str_eq(line, "4")) {
            about_system_menu();
        } else if (str_eq(line, "5")) {
            store_ota::run_ota_app();
        } else if (str_eq(line, "6")) {
            settings_init();
            console_set_color(g_settings.vga_attr);
            console_write_line("All settings restored to defaults.");
        } else {
            console_write_line("Unknown option.");
        }
    }
}

} // namespace trist
