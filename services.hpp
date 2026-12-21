// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::services {

struct WifiProfile { char ssid[32]; char password[64]; uint8_t encrypted; uint8_t used; };
struct BluetoothDevice { char name[32]; uint8_t paired; uint8_t trusted; };

enum class EventSeverity : uint8_t {
    Info = 0,
    Warning,
    Security,
    Error
};

struct EventEntry {
    uint64_t timestamp_ms;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    EventSeverity severity;
    char source[20];
    char message[72];
};

enum class DesktopTheme : uint8_t {
    ClassicTeal = 0,
    MidnightBlue,
    SlateDark,
    EmeraldMatrix
};

enum class WallpaperStyle : uint8_t {
    HorizonGradient = 0,
    BlissHills,
    BlueprintGrid,
    AuroraWaves,
    GeometricMosaic,
    StarfieldNight
};

struct IndexStats {
    uint32_t files;
    uint32_t directories;
    uint64_t total_bytes;
};

struct SecurityState {
    bool defender_enabled;
    bool firewall_enabled;
    bool updates_enabled;
    char language[16];
    WifiProfile wifi[8];
    BluetoothDevice bluetooth[8];
    DesktopTheme theme;
    WallpaperStyle wallpaper;
    uint32_t firewall_blocked_count;
};

inline constexpr size_t kMaxEventLogEntries = 48;

void initialize(SecurityState* state);
void show(const SecurityState* state);
void remember_wifi(SecurityState* state, const char* ssid, const char* password);
void remember_bluetooth(SecurityState* state, const char* name, bool trusted);
void defender_scan(const SecurityState* state);
void firewall_status(const SecurityState* state);

// eventlogd
void log_event(const char* source, EventSeverity severity, const char* message);
size_t event_count();
const EventEntry* get_event(size_t index);
const char* severity_label(EventSeverity sev);
bool flush_event_log(trist::fs::Volume* vol);

// clipboardd
void set_clipboard(const char* text);
const char* get_clipboard();

// notifd
void push_notification(const char* title, const char* body);
void clear_notification();
bool has_notification();
const char* notification_title();
const char* notification_body();

// indexerd
void update_file_index(const trist::fs::Volume* vol);
IndexStats index_stats();

// wallpaperd
void set_theme(SecurityState* state, DesktopTheme theme);
void set_wallpaper(SecurityState* state, WallpaperStyle style);
const char* wallpaper_name(WallpaperStyle style);
uint8_t theme_desktop_attr(DesktopTheme theme);
uint8_t theme_window_attr(DesktopTheme theme);
uint8_t theme_title_active_attr(DesktopTheme theme);
const char* theme_name(DesktopTheme theme);

} // namespace trist::services
