// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "settings.hpp"
#include "api.hpp"
#include "clock.hpp"
#include "devices.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "services.hpp"
#include "store_ota.hpp"
#include "users.hpp"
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

void compliance_region_menu() {
    for (;;) {
        api::UserAgeInfo age_info{};
        const api::Status ast = api::get_user_age_info(age_info);
        api::FederalComplianceStatus comp{};
        (void)api::get_compliance_status(comp);

        console_write_line("");
        console_write_line("--- Federal Law & Regional Age Assurance ---");
        console_write("  Federal compliance active: ");
        print_bool(comp.compliant != 0);
        console_write("  COPPA (15 U.S.C. 6501) protection: ");
        print_bool(g_settings.coppa_parental_gate);
        console_write("  Telemetry minimized (default OFF): ");
        print_bool(!g_settings.telemetry_enabled);
        console_write("  Section 508 High Contrast mode: ");
        print_bool(g_settings.section508_high_contrast);
        console_write("  Signed-in user Age API enabled: ");
        print_bool(g_settings.regional_age_api_enabled);
        if (ast == api::Status::Ok || ast == api::Status::AgeRequired) {
            console_write("  Signed-in account: ");
            console_write_line(age_info.username);
            console_write("  Country / State: ");
            console_write(age_info.country);
            console_write(" / ");
            console_write_line(age_info.state_region);
            console_write("  Stored age: ");
            if (age_info.age_provided) {
                console_write_dec(age_info.age);
                console_write("  bracket=");
                console_write_line(users::age_bracket_name(age_info.age_bracket));
            } else {
                console_write_line(age_info.age_signal_required ? "REQUIRED (not set)" : "Not specified");
            }
        } else {
            console_write_line("  No signed-in user account.");
        }

        console_write_line("  1 - Update Country, State & User Age");
        console_write_line("  2 - Toggle Section 508 High Contrast console");
        console_write_line("  3 - Toggle COPPA Under-13 safeguard policy");
        console_write_line("  4 - Toggle OS Age API signal sharing");
        console_write_line("  0 - Back");
        console_write("compliance> ");

        char line[16];
        console_read_line(line, sizeof(line), true);
        if (str_eq(line, "0")) {
            return;
        } else if (str_eq(line, "1")) {
            users::User* u = users::active_user();
            if (!u) {
                console_write_line("No active signed-in user.");
                continue;
            }
            char c_in[32]{};
            char s_in[32]{};
            char a_in[16]{};
            console_write("Country (e.g. United States, United Kingdom): ");
            console_read_line(c_in, sizeof(c_in), true);
            console_write("State / Region (e.g. California, Texas, or blank): ");
            console_read_line(s_in, sizeof(s_in), true);
            uint16_t age_val = 0;
            bool has_age = false;
            console_write("Age (1-125, required for California/UK, blank to omit): ");
            console_read_line(a_in, sizeof(a_in), true);
            if (a_in[0] != '\0') {
                uint32_t acc = 0;
                bool valid = true;
                for (size_t i = 0; a_in[i] != '\0'; ++i) {
                    if (a_in[i] < '0' || a_in[i] > '9') { valid = false; break; }
                    acc = acc * 10u + static_cast<uint32_t>(a_in[i] - '0');
                }
                if (valid && acc >= 1 && acc <= 125) {
                    age_val = static_cast<uint16_t>(acc);
                    has_age = true;
                }
            }
            if (users::set_user_region_and_age(u, c_in, s_in, age_val, has_age)) {
                u->federal_compliance_ack = 1;
                if (active_volume() && users::active_database()) {
                    (void)users::save_database(active_volume(), users::active_database());
                }
                console_write_line("User region and age updated and saved.");
            } else {
                console_write_line("Rejected: California and United Kingdom require a valid age (1-125).");
            }
        } else if (str_eq(line, "2")) {
            g_settings.section508_high_contrast = !g_settings.section508_high_contrast;
            g_settings.vga_attr = g_settings.section508_high_contrast ? 0x0F : 0x07;
            console_set_color(g_settings.vga_attr);
        } else if (str_eq(line, "3")) {
            g_settings.coppa_parental_gate = !g_settings.coppa_parental_gate;
        } else if (str_eq(line, "4")) {
            g_settings.regional_age_api_enabled = !g_settings.regional_age_api_enabled;
        } else {
            console_write_line("Unknown option.");
        }
    }
}

void personalization_menu() {
    auto* sec = trist::security_state();
    for (;;) {
        console_write_line("");
        console_write_line("--- Personalization & Wallpapers ---");
        if (sec) {
            console_write("  Theme:     "); console_write_line(services::theme_name(sec->theme));
            console_write("  Wallpaper: "); console_write_line(services::wallpaper_name(sec->wallpaper));
        }
        console_write_line("  1-6: Wallpaper (1=Horizon 2=BlissHills 3=Grid 4=Aurora 5=Mosaic 6=Starfield)");
        console_write_line("  7-9: Theme (7=Teal 8=Midnight 9=Slate)   0: Back");
        console_write("personalize> ");
        char line[16];
        console_read_line(line, sizeof(line), true);
        if (str_eq(line, "0")) return;
        if (!sec) continue;
        if (line[0] >= '1' && line[0] <= '6' && line[1] == '\0') {
            services::set_wallpaper(sec, static_cast<services::WallpaperStyle>(line[0] - '1'));
        } else if (str_eq(line, "7")) services::set_theme(sec, services::DesktopTheme::ClassicTeal);
        else if (str_eq(line, "8")) services::set_theme(sec, services::DesktopTheme::MidnightBlue);
        else if (str_eq(line, "9")) services::set_theme(sec, services::DesktopTheme::SlateDark);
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
        console_write_line("  6 - Federal Law, Region & Age Assurance");
        console_write_line("  7 - Personalization, Themes & Wallpapers");
        console_write_line("  8 - Reset settings to defaults");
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
            compliance_region_menu();
        } else if (str_eq(line, "7")) {
            personalization_menu();
        } else if (str_eq(line, "8")) {
            settings_init();
            console_set_color(g_settings.vga_attr);
            console_write_line("All settings restored to defaults.");
        } else {
            console_write_line("Unknown option.");
        }
    }
}

} // namespace trist
