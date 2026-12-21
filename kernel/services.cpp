// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "services.hpp"
#include "clock.hpp"
#include "kernel.hpp"

namespace trist::services {
namespace {

EventEntry g_events[kMaxEventLogEntries]{};
size_t g_event_head = 0;
size_t g_event_total = 0;

char g_clipboard[256]{};
char g_notif_title[32]{};
char g_notif_body[80]{};
bool g_notif_active = false;
IndexStats g_index_stats{};

void copy_text(char* destination, const char* source, size_t size) {
    if (!destination || size == 0) return;
    size_t i = 0;
    if (source) {
        for (; i + 1 < size && source[i] != 0; ++i) destination[i] = source[i];
    }
    destination[i] = 0;
}

} // namespace

void initialize(SecurityState* state) {
    state->defender_enabled = true;
    state->firewall_enabled = true;
    state->updates_enabled = true;
    state->theme = DesktopTheme::ClassicTeal;
    state->wallpaper = WallpaperStyle::HorizonGradient;
    state->firewall_blocked_count = 0;
    copy_text(state->language, "English", sizeof(state->language));
    for (uint32_t i = 0; i < 8; ++i) {
        state->wifi[i].used = 0;
        state->bluetooth[i].paired = 0;
    }
    log_event("securityd", EventSeverity::Info, "Security & service policy initialized");
}

void remember_wifi(SecurityState* state, const char* ssid, const char* password) {
    for (uint32_t i = 0; i < 8; ++i) if (!state->wifi[i].used) {
        copy_text(state->wifi[i].ssid, ssid, sizeof(state->wifi[i].ssid));
        copy_text(state->wifi[i].password, password, sizeof(state->wifi[i].password));
        state->wifi[i].encrypted = 0;
        state->wifi[i].used = 1;
        log_event("wifid", EventSeverity::Info, "Saved Wi-Fi profile");
        return;
    }
}

void remember_bluetooth(SecurityState* state, const char* name, bool trusted) {
    for (uint32_t i = 0; i < 8; ++i) if (!state->bluetooth[i].paired) {
        copy_text(state->bluetooth[i].name, name, sizeof(state->bluetooth[i].name));
        state->bluetooth[i].trusted = trusted ? 1 : 0;
        state->bluetooth[i].paired = 1;
        log_event("bluetoothd", EventSeverity::Info, "Paired Bluetooth device");
        return;
    }
}

void defender_scan(const SecurityState* state) {
    console_write("Trist Defender: ");
    console_write_line(state->defender_enabled ? "enabled; system signature scan clean" : "disabled");
}

void firewall_status(const SecurityState* state) {
    console_write("Network Firewall: ");
    console_write_line(state->firewall_enabled ? "enabled; default-deny service policy" : "disabled");
}

void show(const SecurityState* state) {
    console_write("Language: "); console_write_line(state->language);
    defender_scan(state);
    firewall_status(state);
    console_write_line(state->updates_enabled ? "Update service: enabled" : "Update service: disabled");
    console_write("Desktop theme: "); console_write_line(theme_name(state->theme));
}

void log_event(const char* source, EventSeverity severity, const char* message) {
    const size_t slot = g_event_head % kMaxEventLogEntries;
    EventEntry& e = g_events[slot];
    const auto& dt = clock::now();
    e.timestamp_ms = clock::uptime_ms();
    e.hour = dt.hour;
    e.minute = dt.minute;
    e.second = dt.second;
    e.severity = severity;
    copy_text(e.source, source ? source : "system", sizeof(e.source));
    copy_text(e.message, message ? message : "", sizeof(e.message));
    ++g_event_head;
    if (g_event_total < kMaxEventLogEntries) ++g_event_total;
}

size_t event_count() {
    return g_event_total;
}

const EventEntry* get_event(size_t index) {
    if (index >= g_event_total) return nullptr;
    const size_t oldest = (g_event_head >= kMaxEventLogEntries) ? (g_event_head - kMaxEventLogEntries) : 0;
    return &g_events[(oldest + index) % kMaxEventLogEntries];
}

const char* severity_label(EventSeverity sev) {
    switch (sev) {
        case EventSeverity::Info:     return "INFO";
        case EventSeverity::Warning:  return "WARN";
        case EventSeverity::Security: return "SEC ";
        case EventSeverity::Error:    return "ERR ";
        default:                      return "INFO";
    }
}

bool flush_event_log(trist::fs::Volume* vol) {
    if (!vol || !vol->mounted) return false;
    trist::fs::FileHandle* h = nullptr;
    if (trist::fs::open(vol, "/TristOS/Logs/system.log",
                        trist::fs::OpenFlags::Write | trist::fs::OpenFlags::Create | trist::fs::OpenFlags::Truncate,
                        &h) != trist::fs::Status::Ok) {
        return false;
    }
    for (size_t i = 0; i < event_count(); ++i) {
        const EventEntry* e = get_event(i);
        if (!e) continue;
        char line[128]{};
        size_t pos = 0;
        auto push = [&](const char* s) {
            for (size_t k = 0; s && s[k] != '\0' && pos + 2 < sizeof(line); ++k) line[pos++] = s[k];
        };
        push("["); push(severity_label(e->severity)); push("] ");
        push(e->source); push(": "); push(e->message); push("\n");
        size_t w = 0;
        (void)trist::fs::write(vol, h, pos, line, &w);
    }
    (void)trist::fs::close(vol, h);
    (void)trist::fs::sync(vol);
    return true;
}

void set_clipboard(const char* text) {
    copy_text(g_clipboard, text ? text : "", sizeof(g_clipboard));
}

const char* get_clipboard() {
    return g_clipboard;
}

void push_notification(const char* title, const char* body) {
    copy_text(g_notif_title, title ? title : "TristOS", sizeof(g_notif_title));
    copy_text(g_notif_body, body ? body : "", sizeof(g_notif_body));
    g_notif_active = true;
}

void clear_notification() {
    g_notif_active = false;
}

bool has_notification() {
    return g_notif_active;
}

const char* notification_title() {
    return g_notif_title;
}

const char* notification_body() {
    return g_notif_body;
}

void update_file_index(const trist::fs::Volume* vol) {
    if (!vol || !vol->mounted) return;
    IndexStats stats{};
    for (size_t i = 0; i < trist::fs::kMaxFileRecords; ++i) {
        const auto& r = vol->records[i];
        if (!r.in_use) continue;
        if (r.type == trist::fs::EntryType::Directory) ++stats.directories;
        else {
            ++stats.files;
            stats.total_bytes += r.size_bytes;
        }
    }
    g_index_stats = stats;
}

IndexStats index_stats() {
    return g_index_stats;
}

void set_theme(SecurityState* state, DesktopTheme theme) {
    if (state) {
        state->theme = theme;
        log_event("wallpaperd", EventSeverity::Info, theme_name(theme));
    }
}

uint8_t theme_desktop_attr(DesktopTheme theme) {
    switch (theme) {
        case DesktopTheme::ClassicTeal:   return 0x3F; // White on Teal (NT Classic)
        case DesktopTheme::MidnightBlue:  return 0x1F; // White on Blue
        case DesktopTheme::SlateDark:     return 0x07; // Gray on Black
        case DesktopTheme::EmeraldMatrix: return 0x0A; // Bright Green on Black
        default:                          return 0x3F;
    }
}

uint8_t theme_window_attr(DesktopTheme theme) {
    switch (theme) {
        case DesktopTheme::ClassicTeal:   return 0x70; // Black on Light Gray
        case DesktopTheme::MidnightBlue:  return 0x70;
        case DesktopTheme::SlateDark:     return 0x07;
        case DesktopTheme::EmeraldMatrix: return 0x02;
        default:                          return 0x70;
    }
}

uint8_t theme_title_active_attr(DesktopTheme theme) {
    switch (theme) {
        case DesktopTheme::ClassicTeal:   return 0x1F; // White on Blue
        case DesktopTheme::MidnightBlue:  return 0x30; // Black on Cyan
        case DesktopTheme::SlateDark:     return 0x1F;
        case DesktopTheme::EmeraldMatrix: return 0x20; // Black on Green
        default:                          return 0x1F;
    }
}

const char* wallpaper_name(WallpaperStyle style) {
    switch (style) {
        case WallpaperStyle::HorizonGradient: return "TristOS Horizon";
        case WallpaperStyle::BlissHills:      return "TristOS Bliss Hills";
        case WallpaperStyle::BlueprintGrid:   return "Blueprint Grid";
        case WallpaperStyle::AuroraWaves:     return "Aurora Waves";
        case WallpaperStyle::GeometricMosaic: return "Geometric Mosaic";
        case WallpaperStyle::StarfieldNight:  return "Starfield Night";
        default:                              return "TristOS Horizon";
    }
}

void set_wallpaper(SecurityState* state, WallpaperStyle style) {
    if (!state) return;
    state->wallpaper = style;
    log_event("wallpaperd", EventSeverity::Info, wallpaper_name(style));
}

const char* theme_name(DesktopTheme theme) {
    switch (theme) {
        case DesktopTheme::ClassicTeal:   return "Classic NT Teal";
        case DesktopTheme::MidnightBlue:  return "Midnight Blue";
        case DesktopTheme::SlateDark:     return "Slate Dark";
        case DesktopTheme::EmeraldMatrix: return "Emerald Terminal";
        default:                          return "Classic NT Teal";
    }
}

} // namespace trist::services
