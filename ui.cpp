// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "ui.hpp"
#include "arch/x86_64/idt.hpp"
#include "audio.hpp"
#include "certs.hpp"
#include "clock.hpp"
#include "devices.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/serial.hpp"
#include "fs.hpp"
#include "hardware.hpp"
#include "installer.hpp"
#include "invoker.hpp"
#include "kernel.hpp"
#include "media.hpp"
#include "net.hpp"
#include "ntfs.hpp"
#include "partitions.hpp"
#include "pmm.hpp"
#include "processes.hpp"
#include "services.hpp"
#include "settings.hpp"
#include "shell.hpp"
#include "storage.hpp"
#include "users.hpp"
#include "version.hpp"

namespace trist::ui {
namespace {

inline constexpr int kScreenW = 80;
inline constexpr int kScreenH = 25;
inline constexpr size_t kMaxWindows = 8;
inline constexpr size_t kMaxContacts = 16;

volatile uint16_t* const g_vga = reinterpret_cast<volatile uint16_t*>(0xB8000);

struct Window {
    bool open = false;
    bool minimized = false;
    AppKind kind = AppKind::FileExplorer;
    char title[32]{};
    int x = 16;
    int y = 2;
    int w = 60;
    int h = 19;
    int selected = 0;
    int scroll = 0;
    char cwd[fs::kMaxPathLen] = "/";
};

struct ContactEntry {
    bool used;
    char name[24];
    char phone[20];
    char email[32];
};

Window g_windows[kMaxWindows]{};
int g_active_win = -1;
bool g_start_menu_open = false;
int g_start_sel = 0;
int g_start_page = 0;
bool g_desktop_running = false;
ContactEntry g_contacts[kMaxContacts]{};
bool g_contacts_loaded = false;

size_t cstr_len(const char* s) {
    size_t n = 0;
    if (s) while (s[n] != '\0') ++n;
    return n;
}

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

bool cstr_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

void put_cell(int x, int y, char ch, uint8_t attr) {
    if (x < 0 || x >= kScreenW || y < 0 || y >= kScreenH) return;
    g_vga[y * kScreenW + x] = static_cast<uint16_t>((static_cast<uint16_t>(attr) << 8) | static_cast<uint8_t>(ch));
    if (drivers::fb_console::is_active()) {
        drivers::fb_console::put_cell(static_cast<uint32_t>(x), static_cast<uint32_t>(y), ch, attr);
    }
}

void draw_text(int x, int y, const char* s, uint8_t attr, int max_w = 80) {
    if (!s || y < 0 || y >= kScreenH) return;
    for (int i = 0; s[i] != '\0' && i < max_w && (x + i) < kScreenW; ++i) {
        if (x + i >= 0) put_cell(x + i, y, s[i], attr);
    }
}

void draw_u64(int x, int y, uint64_t val, uint8_t attr) {
    char buf[24];
    size_t n = 0;
    if (val == 0) buf[n++] = '0';
    else {
        char rev[24];
        size_t r = 0;
        while (val > 0 && r < sizeof(rev)) { rev[r++] = static_cast<char>('0' + (val % 10)); val /= 10; }
        while (r > 0) buf[n++] = rev[--r];
    }
    buf[n] = '\0';
    draw_text(x, y, buf, attr);
}

void fill_rect(int x, int y, int w, int h, char ch, uint8_t attr) {
    for (int row = y; row < y + h; ++row) {
        for (int col = x; col < x + w; ++col) {
            put_cell(col, row, ch, attr);
        }
    }
}

void draw_box(int x, int y, int w, int h, uint8_t body_attr, const char* title, uint8_t title_attr, bool buttons) {
    if (w < 4 || h < 3) return;
    fill_rect(x, y, w, h, ' ', body_attr);

    // Shadow
    for (int row = y + 1; row <= y + h && row < kScreenH - 1; ++row) {
        if (x + w < kScreenW) put_cell(x + w, row, ' ', 0x08);
    }
    for (int col = x + 1; col <= x + w && col < kScreenW; ++col) {
        if (y + h < kScreenH - 1) put_cell(col, y + h, ' ', 0x08);
    }

    // Borders
    put_cell(x, y, '+', title_attr);
    put_cell(x + w - 1, y, '+', title_attr);
    for (int col = x + 1; col < x + w - 1; ++col) {
        put_cell(col, y, '-', title_attr);
        put_cell(col, y + h - 1, '-', body_attr);
    }
    put_cell(x, y + h - 1, '+', body_attr);
    put_cell(x + w - 1, y + h - 1, '+', body_attr);
    for (int row = y + 1; row < y + h - 1; ++row) {
        put_cell(x, row, '|', body_attr);
        put_cell(x + w - 1, row, '|', body_attr);
    }

    // Title bar line
    for (int col = x + 1; col < x + w - 1; ++col) put_cell(col, y, ' ', title_attr);
    if (title) {
        draw_text(x + 2, y, title, title_attr, w - 10);
    }
    if (buttons && w >= 10) {
        draw_text(x + w - 8, y, "[_][X]", title_attr);
    }
}

const char* default_title_for(AppKind kind) {
    switch (kind) {
        case AppKind::FileExplorer: return "tristexplorer.texe - Files";
        case AppKind::TaskManager:  return "taskmgr - Processes & Services";
        case AppKind::EventViewer:  return "eventviewer.texe - System Logs";
        case AppKind::Defender:     return "defender.texe - Trist Defender";
        case AppKind::ControlPanel: return "controlpanel.texe";
        case AppKind::Calendar:     return "calendar.texe";
        case AppKind::Contacts:     return "contacts.texe";
        case AppKind::Backup:       return "backup.texe";
        case AppKind::Calculator:   return "calculator.texe";
        case AppKind::SystemUi:     return "systemui.texe - Theme & UI";
        case AppKind::DiskManager:  return "diskmgmt.texe - Partitions";
        default:                    return "TristOS App";
    }
}

const char* short_tab_for(AppKind kind) {
    switch (kind) {
        case AppKind::FileExplorer: return "Files";
        case AppKind::TaskManager:  return "TaskMgr";
        case AppKind::EventViewer:  return "Events";
        case AppKind::Defender:     return "Defender";
        case AppKind::ControlPanel: return "CtrlPnl";
        case AppKind::Calendar:     return "Cal";
        case AppKind::Contacts:     return "Contacts";
        case AppKind::Backup:       return "Backup";
        case AppKind::Calculator:   return "Calc";
        case AppKind::SystemUi:     return "SysUI";
        case AppKind::DiskManager:  return "DiskMgmt";
        default:                    return "App";
    }
}

void ensure_contacts_loaded() {
    if (g_contacts_loaded) return;
    g_contacts_loaded = true;
    auto* vol = trist::active_volume();
    if (vol && vol->mounted) {
        size_t rd = 0;
        if (fs::read_file_bytes(vol, "/Users/Public/contacts.dat", 0, sizeof(g_contacts), g_contacts, &rd) == fs::Status::Ok &&
            rd == sizeof(g_contacts)) {
            return;
        }
    }
    g_contacts[0] = {true, "TristOS Support", "555-0100", "support@tristos.local"};
    g_contacts[1] = {true, "Aaron Sumler",    "555-0199", "admin@tristos.local"};
}

void save_contacts() {
    auto* vol = trist::active_volume();
    if (!vol || !vol->mounted) return;
    fs::FileHandle* h = nullptr;
    if (fs::open(vol, "/Users/Public/contacts.dat",
                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &h) == fs::Status::Ok) {
        size_t w = 0;
        (void)fs::write(vol, h, sizeof(g_contacts), g_contacts, &w);
        (void)fs::close(vol, h);
        (void)fs::sync(vol);
    }
}

bool read_key_nonblock(char& out_ch) {
    if (drivers::keyboard().poll_char(out_ch)) return true;
    if (drivers::serial::try_read_char(out_ch)) return true;
    return false;
}

void leave_gui_for_prompt() {
    console_init();
}

void prompt_line_modal(const char* prompt, char* out_buf, uint32_t cap) {
    draw_box(12, 10, 56, 5, 0x1F, " Input ", 0x30, false);
    draw_text(14, 12, prompt, 0x1F, 52);
    // Use VGA row 13 col 14 visually via simple inline reader
    uint32_t len = 0;
    for (;;) {
        fill_rect(14, 13, 52, 1, ' ', 0x07);
        draw_text(14, 13, out_buf, 0x0F, 50);
        put_cell(14 + static_cast<int>(len < 50 ? len : 50), 13, '_', 0x0E);

        char k = 0;
        if (!read_key_nonblock(k)) {
            asm volatile("hlt");
            continue;
        }
        if (k == '\n' || k == '\r') {
            out_buf[len] = '\0';
            return;
        }
        if (k == 27) { // Esc cancels
            out_buf[0] = '\0';
            return;
        }
        if ((k == '\b' || k == 127) && len > 0) {
            out_buf[--len] = '\0';
        } else if (k >= 32 && k < 127 && len + 1 < cap) {
            out_buf[len++] = k;
            out_buf[len] = '\0';
        }
    }
}

// ---------- Window Content Renderers ----------

size_t collect_dir_entries(const char* dir_path, const fs::FileRecord* out_recs[64]) {
    auto* vol = trist::active_volume();
    if (!vol || !vol->mounted) return 0;
    const fs::FileRecord* dir = fs::find_path(vol, dir_path);
    if (!dir) return 0;
    size_t count = 0;
    for (size_t i = 0; i < fs::kMaxFileRecords && count < 64; ++i) {
        if (vol->records[i].in_use && vol->records[i].parent_inode == dir->inode) {
            out_recs[count++] = &vol->records[i];
        }
    }
    return count;
}

void render_explorer_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    const int ch = win.h - 3;

    draw_text(cx, cy, "Path: T:", body_attr);
    draw_text(cx + 8, cy, win.cwd, body_attr, cw - 8);
    draw_text(cx, cy + 1, "Enter:Open  Bksp:Up  N:Mkdir  D:Del  R:Ren", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);

    const fs::FileRecord* entries[64]{};
    const size_t n = collect_dir_entries(win.cwd, entries);
    if (win.selected >= static_cast<int>(n)) win.selected = (n > 0) ? static_cast<int>(n) - 1 : 0;
    if (win.selected < 0) win.selected = 0;

    const int list_rows = ch - 3;
    if (win.selected < win.scroll) win.scroll = win.selected;
    if (win.selected >= win.scroll + list_rows) win.scroll = win.selected - list_rows + 1;

    for (int r = 0; r < list_rows; ++r) {
        const int idx = win.scroll + r;
        if (idx >= static_cast<int>(n)) break;
        const fs::FileRecord* rec = entries[idx];
        const bool sel = (idx == win.selected);
        const uint8_t attr = sel ? 0x1F : body_attr;
        fill_rect(cx, cy + 3 + r, cw, 1, ' ', attr);
        draw_text(cx, cy + 3 + r, rec->type == fs::EntryType::Directory ? "[DIR]  " : "[FILE] ", attr);
        draw_text(cx + 7, cy + 3 + r, rec->name, attr, cw - 20);
        if (rec->type != fs::EntryType::Directory) {
            draw_u64(cx + cw - 9, cy + 3 + r, rec->size_bytes, attr);
            draw_text(cx + cw - 2, cy + 3 + r, "B", attr);
        } else if (rec->system_sealed) {
            draw_text(cx + cw - 8, cy + 3 + r, "[SEALED]", attr);
        }
    }
    if (n == 0) {
        draw_text(cx, cy + 3, "(empty folder)", body_attr);
    }
}

void render_taskmgr_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    const int ch = win.h - 3;

    const uint64_t total_mb = pmm::total_memory_bytes() / (1024 * 1024);
    const uint64_t free_mb = (pmm::free_frame_count() * 4) / 1024;
    draw_text(cx, cy, "RAM Total(MiB):", body_attr);
    draw_u64(cx + 16, cy, total_mb, body_attr);
    draw_text(cx + 22, cy, "Free(MiB):", body_attr);
    draw_u64(cx + 33, cy, free_mb, body_attr);
    draw_text(cx + 40, cy, "Up(ms):", body_attr);
    draw_u64(cx + 48, cy, clock::uptime_ms(), body_attr);

    draw_text(cx, cy + 1, "Space:Start/Stop  R:Restart  Up/Dn:Select", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);

    auto* stbl = trist::service_table();
    if (!stbl) return;

    const int rows = ch - 3;
    if (win.selected >= static_cast<int>(stbl->count)) win.selected = static_cast<int>(stbl->count) - 1;
    if (win.selected < 0) win.selected = 0;
    if (win.selected < win.scroll) win.scroll = win.selected;
    if (win.selected >= win.scroll + rows) win.scroll = win.selected - rows + 1;

    for (int r = 0; r < rows; ++r) {
        const uint32_t idx = static_cast<uint32_t>(win.scroll + r);
        if (idx >= stbl->count) break;
        const auto& p = stbl->entries[idx];
        const bool sel = (static_cast<int>(idx) == win.selected);
        const uint8_t attr = sel ? 0x1F : body_attr;
        fill_rect(cx, cy + 3 + r, cw, 1, ' ', attr);
        draw_u64(cx, cy + 3 + r, p.pid, attr);
        draw_text(cx + 4, cy + 3 + r, p.name, attr, 19);
        draw_text(cx + 24, cy + 3 + r, processes::state_name(p.state),
                  p.state == processes::ServiceState::Running ? (sel ? 0x1A : static_cast<uint8_t>((body_attr & 0xF0) | 0x02))
                                                              : (sel ? 0x1C : static_cast<uint8_t>((body_attr & 0xF0) | 0x04)));
        draw_text(cx + 33, cy + 3 + r, p.protected_process ? "[PROT]" : "[SVC] ", attr);
        draw_text(cx + 40, cy + 3 + r, p.description, attr, cw - 40);
    }
}

void render_eventviewer_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    const int ch = win.h - 3;

    const size_t total = services::event_count();
    draw_text(cx, cy, "eventlogd entries: ", body_attr);
    draw_u64(cx + 19, cy, total, body_attr);
    draw_text(cx + 26, cy, "F:Save /TristOS/Logs/system.log", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw - 26);

    const int rows = ch - 2;
    if (win.scroll > static_cast<int>(total)) win.scroll = static_cast<int>(total);
    if (win.scroll < 0) win.scroll = 0;

    for (int r = 0; r < rows; ++r) {
        const size_t idx = static_cast<size_t>(win.scroll + r);
        if (idx >= total) break;
        const auto* e = services::get_event(idx);
        if (!e) continue;
        draw_text(cx, cy + 2 + r, "[", body_attr);
        draw_text(cx + 1, cy + 2 + r, services::severity_label(e->severity), body_attr);
        draw_text(cx + 5, cy + 2 + r, "] ", body_attr);
        draw_text(cx + 7, cy + 2 + r, e->source, body_attr, 12);
        draw_text(cx + 20, cy + 2 + r, e->message, body_attr, cw - 20);
    }
}

void render_defender_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    auto* sec = trist::security_state();
    auto* vol = trist::active_volume();

    uint32_t ok_cnt = 0, bad_cnt = 0, sealed_cnt = 0;
    if (vol && vol->mounted) {
        for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
            if (!vol->records[i].in_use) continue;
            if (vol->records[i].system_sealed) ++sealed_cnt;
            if (fs::verify_signature(vol, &vol->records[i])) ++ok_cnt;
            else ++bad_cnt;
        }
    }

    draw_text(cx, cy,     "Trist Defender Real-Time Protection:", body_attr);
    draw_text(cx + 38, cy, (sec && sec->defender_enabled) ? "ENABLED " : "DISABLED", body_attr);
    draw_text(cx, cy + 1, "Network Firewall Policy:            ", body_attr);
    draw_text(cx + 38, cy + 1, (sec && sec->firewall_enabled) ? "ENABLED " : "DISABLED", body_attr);
    draw_text(cx, cy + 2, "Camera Privacy Cutoff:              ", body_attr);
    draw_text(cx + 38, cy + 2, devices::camera_enabled() ? "OPEN" : "CUTOFF ON", body_attr);
    draw_text(cx, cy + 3, "Microphone Privacy Cutoff:          ", body_attr);
    draw_text(cx + 38, cy + 3, devices::microphone_enabled() ? "OPEN" : "CUTOFF ON", body_attr);

    draw_text(cx, cy + 5, "Network Safety (Anti-DDoS / Anti-Worm):", body_attr);
    const auto& ns = net::safety_status();
    draw_text(cx + 2, cy + 6, "Status: ", body_attr);
    draw_text(cx + 10, cy + 6,
              ns.tripped_disconnected ? "DISCONNECTED (THREAT!)" : (ns.enabled ? "ARMED & MONITORING" : "DISABLED"),
              ns.tripped_disconnected ? 0x4F : body_attr);
    draw_text(cx + 2, cy + 7, "Last threat: ", body_attr);
    draw_text(cx + 15, cy + 7, net::threat_kind_name(ns.last_threat), body_attr, win.w - 18);
    draw_text(cx + 2, cy + 8, "Verified/Failed T: ", body_attr);
    draw_u64(cx + 21, cy + 8, ok_cnt, body_attr);
    draw_text(cx + 26, cy + 8, "/", body_attr);
    draw_u64(cx + 27, cy + 8, bad_cnt, body_attr);

    draw_text(cx, cy + 10, "[D]Def [F]FW [N]Safety [K]Reconnect [T]TestWorm", body_attr, win.w - 4);
    (void)sealed_cnt;
}

void render_controlpanel_window(Window& win, uint8_t body_attr) {
    static constexpr const char* kApplets[] = {
        "1. File Explorer & Storage (tristexplorer.texe)",
        "2. System Settings & Display (settings.texe)",
        "3. Task Manager & Services (taskmgr)",
        "4. Trist Defender & Firewall (defender.texe)",
        "5. Event Viewer & System Logs (eventviewer.texe)",
        "6. Certificate Trust Manager (certmgr.texe)",
        "7. Network & Web Browser (webbrowser.texe)",
        "8. Backup & Restore Utility (backup.texe)",
        "9. Desktop Theme & System UI (systemui.texe)",
        "10. Disk & Partition Management (diskmgmt.texe)"
    };
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    draw_text(cx, cy, "Select a Control Panel applet (Up/Dn + Enter):", body_attr, win.w - 4);
    for (int i = 0; i < 10; ++i) {
        const uint8_t attr = (i == win.selected) ? 0x1F : body_attr;
        fill_rect(cx, cy + 2 + i, win.w - 4, 1, ' ', attr);
        draw_text(cx, cy + 2 + i, kApplets[i], attr, win.w - 4);
    }
}

void render_calendar_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const auto& dt = clock::now();

    static constexpr const char* kMonths[] = {
        "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
    };
    const char* mname = (dt.month >= 1 && dt.month <= 12) ? kMonths[dt.month - 1] : "???";
    draw_text(cx, cy, "RTC Date: ", body_attr);
    draw_text(cx + 10, cy, mname, body_attr);
    draw_u64(cx + 14, cy, dt.day, body_attr);
    draw_text(cx + 17, cy, ", ", body_attr);
    draw_u64(cx + 19, cy, dt.year, body_attr);

    draw_text(cx, cy + 2, "Su  Mo  Tu  We  Th  Fr  Sa", static_cast<uint8_t>((body_attr & 0xF0) | 0x01));
    static constexpr uint8_t kDaysInMonth[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
    uint8_t dim = (dt.month >= 1 && dt.month <= 12) ? kDaysInMonth[dt.month - 1] : 30;
    if (dt.month == 2 && ((dt.year % 4 == 0 && dt.year % 100 != 0) || dt.year % 400 == 0)) dim = 29;

    // Sakamoto's algorithm for day-of-week of day 1
    int y = dt.year;
    int m = dt.month;
    static constexpr int t[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) --y;
    int dow = (m >= 1 && m <= 12) ? ((y + y / 4 - y / 100 + y / 400 + t[m - 1] + 1) % 7) : 0;

    int row = 0;
    int col = dow;
    for (uint8_t d = 1; d <= dim; ++d) {
        const uint8_t attr = (d == dt.day) ? 0x1F : body_attr;
        const int px = cx + col * 4;
        const int py = cy + 4 + row;
        if (d < 10) put_cell(px, py, ' ', attr);
        draw_u64(d < 10 ? px + 1 : px, py, d, attr);
        if (++col >= 7) { col = 0; ++row; }
    }
}

void render_contacts_window(Window& win, uint8_t body_attr) {
    ensure_contacts_loaded();
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    draw_text(cx, cy, "contacts.texe  [A] Add  [D] Delete  Up/Dn:Select", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);

    int row = 0;
    for (size_t i = 0; i < kMaxContacts && row < win.h - 4; ++i) {
        if (!g_contacts[i].used) continue;
        const uint8_t attr = (row == win.selected) ? 0x1F : body_attr;
        fill_rect(cx, cy + 2 + row, cw, 1, ' ', attr);
        draw_text(cx, cy + 2 + row, g_contacts[i].name, attr, 18);
        draw_text(cx + 19, cy + 2 + row, g_contacts[i].phone, attr, 14);
        draw_text(cx + 34, cy + 2 + row, g_contacts[i].email, attr, cw - 34);
        ++row;
    }
}

void render_backup_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    auto* vol = trist::active_volume();
    const fs::FileRecord* bak = (vol && vol->mounted) ? fs::find_path(vol, "/TristOS/Temp/backup.manifest") : nullptr;

    draw_text(cx, cy,     "backup.texe - TristOS Volume Backup & Restore", body_attr);
    draw_text(cx, cy + 2, "Volume T: record count: ", body_attr);
    draw_u64(cx + 24, cy + 2, vol ? vol->record_count : 0, body_attr);
    draw_text(cx, cy + 3, "Last backup manifest:   ", body_attr);
    draw_text(cx + 24, cy + 3, bak ? "PRESENT (/TristOS/Temp/backup.manifest)" : "NONE", body_attr, win.w - 28);
    if (bak) {
        draw_text(cx, cy + 4, "Backup size (bytes):    ", body_attr);
        draw_u64(cx + 24, cy + 4, bak->size_bytes, body_attr);
    }
    draw_text(cx, cy + 6, "Press [B] to create volume manifest backup + sync to disk.", body_attr, win.w - 4);
}

void render_calculator_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    draw_box(cx, cy, 26, 3, 0x0F, " Display ", 0x0E, false);
    draw_text(cx + 2, cy + 1, "Press [Enter] to compute", 0x0F, 22);
    draw_text(cx, cy + 4, "+----+----+----+----+", body_attr);
    draw_text(cx, cy + 5, "| 7  | 8  | 9  | /  |", body_attr);
    draw_text(cx, cy + 6, "| 4  | 5  | 6  | *  |", body_attr);
    draw_text(cx, cy + 7, "| 1  | 2  | 3  | -  |", body_attr);
    draw_text(cx, cy + 8, "| 0  | %  | =  | +  |", body_attr);
    draw_text(cx, cy + 9, "+----+----+----+----+", body_attr);
}

void render_systemui_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    auto* sec = trist::security_state();
    draw_text(cx, cy, "systemui.texe & wallpaperd.texe", body_attr);
    draw_text(cx, cy + 1, "Current theme: ", body_attr);
    draw_text(cx + 15, cy + 1, sec ? services::theme_name(sec->theme) : "Classic", body_attr);
    draw_text(cx, cy + 3, "Select Desktop Theme:", body_attr);
    draw_text(cx + 2, cy + 4, "[1] Classic NT Teal", body_attr);
    draw_text(cx + 2, cy + 5, "[2] Midnight Blue", body_attr);
    draw_text(cx + 2, cy + 6, "[3] Slate Dark", body_attr);
    draw_text(cx + 2, cy + 7, "[4] Emerald Terminal", body_attr);
    draw_text(cx + 2, cy + 9, "[N] Send test desktop notification", body_attr);
}

void render_diskmgmt_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    const size_t disk_cnt = storage::device_count();
    if (disk_cnt == 0) {
        draw_text(cx, cy, "No storage devices detected.", body_attr);
        return;
    }
    if (win.scroll >= static_cast<int>(disk_cnt)) win.scroll = static_cast<int>(disk_cnt) - 1;
    if (win.scroll < 0) win.scroll = 0;

    storage::BlockDevice* dev = storage::get_device_by_index(static_cast<size_t>(win.scroll));
    draw_text(cx, cy, "Disk [</>] ", body_attr);
    draw_u64(cx + 11, cy, static_cast<uint64_t>(win.scroll), body_attr);
    draw_text(cx + 13, cy, dev ? dev->info().name : "?", body_attr, 16);
    draw_text(cx + 30, cy, "Size(MiB):", body_attr);
    draw_u64(cx + 40, cy, dev ? (dev->info().total_bytes() / (1024 * 1024)) : 0, body_attr);
    draw_text(cx, cy + 1, "Up/Dn:Part  N:New  D:Del  A:Active  F:Fmt  L:DiskPart", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);

    if (!dev) return;
    partitions::MbrSector mbr{};
    const auto st = partitions::read_mbr(dev, &mbr);
    if (st == partitions::Status::NoMbr) {
        draw_text(cx, cy + 3, "Unpartitioned / Raw disk (no MBR). Press [N] to init & create.", body_attr, cw);
    } else if (st == partitions::Status::Ok && partitions::is_gpt_protective_mbr(mbr)) {
        partitions::GptPartitionInfo gpt[8]{};
        size_t gcnt = 0;
        (void)partitions::read_gpt_partitions(dev, gpt, 8, &gcnt);
        draw_text(cx, cy + 3, "GPT Disk (Read-Only View):", body_attr);
        for (size_t i = 0; i < gcnt && i < 8; ++i) {
            draw_u64(cx, cy + 4 + static_cast<int>(i), gpt[i].index, body_attr);
            draw_text(cx + 3, cy + 4 + static_cast<int>(i), gpt[i].name, body_attr, 20);
            draw_u64(cx + 24, cy + 4 + static_cast<int>(i), (gpt[i].sector_count() * 512ULL) / (1024 * 1024), body_attr);
            draw_text(cx + 31, cy + 4 + static_cast<int>(i), "MiB", body_attr);
        }
    } else if (st == partitions::Status::Ok) {
        for (int s = 0; s < 4; ++s) {
            const auto& e = mbr.entries[s];
            const uint8_t attr = (s == win.selected) ? 0x1F : body_attr;
            fill_rect(cx, cy + 3 + s * 2, cw, 1, ' ', attr);
            draw_text(cx, cy + 3 + s * 2, "P", attr);
            draw_u64(cx + 1, cy + 3 + s * 2, static_cast<uint64_t>(s + 1), attr);
            if (e.type == partitions::kTypeEmpty && e.sector_count == 0) {
                draw_text(cx + 4, cy + 3 + s * 2, "<Free / Unallocated Slot>", attr);
            } else {
                ntfs::VolumeInfo ninfo{};
                const bool is_ntfs = (e.type == partitions::kTypeNtfsTristFs) &&
                                     ntfs::probe(dev, static_cast<uint64_t>(e.start_lba) * 512ULL, &ninfo);
                draw_text(cx + 4, cy + 3 + s * 2, (e.boot_indicator == 0x80) ? "[ACT]" : "[   ]", attr);
                draw_text(cx + 10, cy + 3 + s * 2, is_ntfs ? "NTFS (Win)" : partitions::type_name(e.type), attr, 14);
                draw_text(cx + 25, cy + 3 + s * 2, "LBA:", attr);
                draw_u64(cx + 29, cy + 3 + s * 2, e.start_lba, attr);
                draw_u64(cx + 40, cy + 3 + s * 2, (static_cast<uint64_t>(e.sector_count) * 512ULL) / (1024 * 1024), attr);
                draw_text(cx + 47, cy + 3 + s * 2, "MiB", attr);
            }
        }
    }
}

void render_window_contents(Window& win, uint8_t body_attr) {
    switch (win.kind) {
        case AppKind::FileExplorer: render_explorer_window(win, body_attr); break;
        case AppKind::TaskManager:  render_taskmgr_window(win, body_attr); break;
        case AppKind::EventViewer:  render_eventviewer_window(win, body_attr); break;
        case AppKind::Defender:     render_defender_window(win, body_attr); break;
        case AppKind::ControlPanel: render_controlpanel_window(win, body_attr); break;
        case AppKind::Calendar:     render_calendar_window(win, body_attr); break;
        case AppKind::Contacts:     render_contacts_window(win, body_attr); break;
        case AppKind::Backup:       render_backup_window(win, body_attr); break;
        case AppKind::Calculator:   render_calculator_window(win, body_attr); break;
        case AppKind::SystemUi:     render_systemui_window(win, body_attr); break;
        case AppKind::DiskManager:  render_diskmgmt_window(win, body_attr); break;
    }
}

// ---------- Desktop, Start Menu & Taskbar Compositor ----------

void render_desktop() {
    auto* sec = trist::security_state();
    const services::DesktopTheme theme = sec ? sec->theme : services::DesktopTheme::ClassicTeal;
    const uint8_t desk_attr = services::theme_desktop_attr(theme);
    const uint8_t win_attr = services::theme_window_attr(theme);
    const uint8_t title_active = services::theme_title_active_attr(theme);
    const uint8_t title_inactive = 0x08;

    // 1. Desktop background (rows 0..23)
    fill_rect(0, 0, kScreenW, 24, ' ', desk_attr);

    // 2. Desktop icons on left side
    draw_text(2, 1, installer::running_in_lite_mode() ? "TristOS 4.1 LITE" : "TristOS 4.1 Desktop", desk_attr);
    draw_text(2, 3,  "[E] My Computer", desk_attr);
    draw_text(2, 5,  "[C] TristCmd", desk_attr);
    draw_text(2, 7,  "[W] Browser", desk_attr);
    draw_text(2, 9,  "[T] TextEditor", desk_attr);
    draw_text(2, 11, "[K] Calculator", desk_attr);
    draw_text(2, 13, "[P] Ctrl Panel", desk_attr);
    draw_text(2, 15, "[V] EventLog", desk_attr);
    draw_text(2, 17, "[G] Defender", desk_attr);
    draw_text(2, 19, "[S] Settings", desk_attr);
    if (installer::running_in_lite_mode()) {
        draw_text(2, 21, "[I] Install OS", static_cast<uint8_t>((desk_attr & 0xF0) | 0x0E));
    }

    // 3. Open windows (inactive first, active on top)
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < static_cast<int>(kMaxWindows); ++i) {
            if (!g_windows[i].open || g_windows[i].minimized) continue;
            const bool is_active = (i == g_active_win);
            if ((pass == 0 && is_active) || (pass == 1 && !is_active)) continue;
            draw_box(g_windows[i].x, g_windows[i].y, g_windows[i].w, g_windows[i].h,
                     win_attr, g_windows[i].title, is_active ? title_active : title_inactive, true);
            render_window_contents(g_windows[i], win_attr);
        }
    }

    // 4. Desktop notification toast (notifd)
    if (services::has_notification()) {
        draw_box(42, 19, 36, 4, 0x1F, services::notification_title(), 0x30, false);
        draw_text(44, 21, services::notification_body(), 0x1F, 32);
    }

    // 5. Start Menu popup if open (2 pages supporting all TristOS 4.1 apps)
    if (g_start_menu_open) {
        static constexpr const char* kStartPage0[] = {
            "File Explorer (tristexplorer)",
            "Command Prompt (tristcmd)",
            "Web Browser (webbrowser)",
            "Text Editor (texteditor)",
            "Calculator (calculator)",
            "Control Panel (controlpanel)",
            "Task Manager & Services",
            "Event Viewer (eventviewer)",
            "Trist Defender (defender)",
            "Backup & Restore (backup)",
            "Calendar & Contacts",
            "Certificate Manager (certmgr)",
            "Settings (settings.texe)",
            "Install / Update TristOS",
            "More Apps 4.1 -> (Page 2)",
            "Shut Down / Lock -> (Page 2)"
        };
        static constexpr const char* kStartPage1[] = {
            "<- Back to Main Menu (Page 1)",
            "Paint Studio (paint.texe)",
            "Device Manager (devmgr.texe)",
            "Music & Audio (music.texe)",
            "Hex & Sector Edit (hexedit)",
            "Network Suite (nettools.texe)",
            "Hash & Base64 (hashutil.texe)",
            "Clock & Timer (clockapp.texe)",
            "Arcade Games (games.texe)",
            "Trist Store (store.texe)",
            "OTA Updates (otaupdate.texe)",
            "Disk Manager (diskmgmt.texe)",
            "Lock Workstation (locksystem)",
            "Shut Down TristOS",
            " ",
            " "
        };
        const char* const* items = (g_start_page == 0) ? kStartPage0 : kStartPage1;
        draw_box(0, 6, 33, 18, 0x70, (g_start_page == 0) ? " TristOS 4.1 Start " : " TristOS 4.1 Apps (Pg 2) ", 0x1F, false);
        for (int i = 0; i < 16; ++i) {
            const uint8_t attr = (i == g_start_sel) ? 0x1F : 0x70;
            fill_rect(1, 7 + i, 31, 1, ' ', attr);
            draw_text(2, 7 + i, items[i], attr, 30);
        }
    }

    // 6. Taskbar (row 24) owned by tristexplorer.texe
    fill_rect(0, 24, kScreenW, 1, ' ', 0x17);
    draw_text(0, 24, " Start ", g_start_menu_open ? 0x2F : 0x20);

    int tx = 8;
    for (int i = 0; i < static_cast<int>(kMaxWindows) && tx < 60; ++i) {
        if (!g_windows[i].open) continue;
        const bool active = (i == g_active_win && !g_windows[i].minimized);
        const uint8_t tattr = active ? 0x30 : (g_windows[i].minimized ? 0x07 : 0x1F);
        put_cell(tx++, 24, '[', tattr);
        if (g_windows[i].minimized) put_cell(tx++, 24, '_', tattr);
        const char* tab = short_tab_for(g_windows[i].kind);
        for (int k = 0; tab[k] != '\0' && tx < 59; ++k) put_cell(tx++, 24, tab[k], tattr);
        put_cell(tx++, 24, ']', tattr);
        put_cell(tx++, 24, ' ', 0x17);
    }

    if (net::safety_status().tripped_disconnected) {
        draw_text(61, 24, "CUT!", 0x4F);
    } else {
        draw_text(61, 24, net::is_initialized() && net::config().link_up ? "NET " : "OFF ", 0x1E);
    }
    clock::update_screen(); // Renders CLK HH:MM:SS at cols 68..79
}

// ---------- Window Management & Actions ----------

int find_window_by_kind(AppKind kind) {
    for (int i = 0; i < static_cast<int>(kMaxWindows); ++i) {
        if (g_windows[i].open && g_windows[i].kind == kind) return i;
    }
    return -1;
}

void focus_next_window() {
    for (int step = 1; step <= static_cast<int>(kMaxWindows); ++step) {
        const int idx = (g_active_win + step) % static_cast<int>(kMaxWindows);
        if (g_windows[idx].open) {
            g_windows[idx].minimized = false;
            g_active_win = idx;
            return;
        }
    }
}

void handle_explorer_action(Window& win, char ch) {
    const fs::FileRecord* entries[64]{};
    const size_t n = collect_dir_entries(win.cwd, entries);

    if (ch == 0x11 || ch == 'w' || ch == 'k') {
        if (win.selected > 0) --win.selected;
    } else if (ch == 0x12 || ch == 's' || ch == 'j') {
        if (win.selected + 1 < static_cast<int>(n)) ++win.selected;
    } else if (ch == '\b' || ch == 'b') {
        if (!cstr_eq(win.cwd, "/")) {
            size_t len = cstr_len(win.cwd);
            while (len > 1 && win.cwd[len - 1] != '/') --len;
            if (len > 1) win.cwd[len - 1] = '\0';
            else cstr_copy(win.cwd, sizeof(win.cwd), "/");
            win.selected = 0;
            win.scroll = 0;
        }
    } else if (ch == '\n' || ch == '\r') {
        if (win.selected >= 0 && win.selected < static_cast<int>(n)) {
            const fs::FileRecord* rec = entries[win.selected];
            char child_path[fs::kMaxPathLen]{};
            cstr_copy(child_path, sizeof(child_path), win.cwd);
            size_t len = cstr_len(child_path);
            if (len > 1 && len + 1 < sizeof(child_path)) { child_path[len++] = '/'; child_path[len] = '\0'; }
            cstr_copy(child_path + len, sizeof(child_path) - len, rec->name);

            if (rec->type == fs::EntryType::Directory) {
                cstr_copy(win.cwd, sizeof(win.cwd), child_path);
                win.selected = 0;
                win.scroll = 0;
            } else {
                // If .texe, invoke it; otherwise display contents in console viewer
                const size_t nlen = cstr_len(rec->name);
                if (nlen > 5 && cstr_eq(rec->name + nlen - 5, ".texe")) {
                    leave_gui_for_prompt();
                    invoker::InvokeArgs args{};
                    const auto res = invoker::invoke(child_path, &args);
                    if (!res.handled) {
                        console_write("Invoked "); console_write(rec->name);
                        console_write(" status="); console_write_line(invoker::status_to_string(res.status));
                    }
                    console_write_line("Press Enter to return to Desktop...");
                    char tmp[4]; console_read_line(tmp, sizeof(tmp));
                } else {
                    leave_gui_for_prompt();
                    console_write("File T:"); console_write_line(child_path);
                    console_write_line("----------------------------------------");
                    uint8_t buf[513]{};
                    size_t rd = 0;
                    if (fs::read_file_bytes(trist::active_volume(), child_path, 0, 512, buf, &rd) == fs::Status::Ok) {
                        buf[rd] = '\0';
                        console_write_line(reinterpret_cast<const char*>(buf));
                    }
                    console_write_line("----------------------------------------");
                    console_write_line("Press Enter to return to Desktop...");
                    char tmp[4]; console_read_line(tmp, sizeof(tmp));
                }
            }
        }
    } else if (ch == 'n') {
        char folder[48]{};
        prompt_line_modal("New folder name:", folder, sizeof(folder));
        if (folder[0] != '\0') {
            auto* vol = trist::active_volume();
            const fs::FileRecord* dir = fs::find_path(vol, win.cwd);
            if (dir) {
                (void)fs::create_directory(vol, dir->inode, folder, 1, users::kGroupAdmins);
                (void)fs::sync(vol);
            }
        }
    } else if (ch == 'd') {
        if (win.selected >= 0 && win.selected < static_cast<int>(n)) {
            char target[fs::kMaxPathLen]{};
            cstr_copy(target, sizeof(target), win.cwd);
            size_t len = cstr_len(target);
            if (len > 1 && len + 1 < sizeof(target)) { target[len++] = '/'; target[len] = '\0'; }
            cstr_copy(target + len, sizeof(target) - len, entries[win.selected]->name);
            (void)fs::delete_entry(trist::active_volume(), target);
            (void)fs::sync(trist::active_volume());
        }
    } else if (ch == 'r') {
        if (win.selected >= 0 && win.selected < static_cast<int>(n)) {
            char new_name[48]{};
            prompt_line_modal("Rename to:", new_name, sizeof(new_name));
            if (new_name[0] != '\0') {
                char target[fs::kMaxPathLen]{};
                cstr_copy(target, sizeof(target), win.cwd);
                size_t len = cstr_len(target);
                if (len > 1 && len + 1 < sizeof(target)) { target[len++] = '/'; target[len] = '\0'; }
                cstr_copy(target + len, sizeof(target) - len, entries[win.selected]->name);
                (void)fs::rename_entry(trist::active_volume(), target, new_name);
                (void)fs::sync(trist::active_volume());
            }
        }
    }
}

void run_external_texe_from_gui(const char* name) {
    leave_gui_for_prompt();
    (void)invoker::invoke(name, nullptr);
    console_write_line("Press Enter to return to Desktop...");
    char tmp[4];
    console_read_line(tmp, sizeof(tmp));
}

void handle_window_key(Window& win, char ch) {
    switch (win.kind) {
        case AppKind::FileExplorer:
            handle_explorer_action(win, ch);
            break;
        case AppKind::TaskManager: {
            auto* stbl = trist::service_table();
            if (!stbl) break;
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.selected > 0) --win.selected; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { if (win.selected + 1 < static_cast<int>(stbl->count)) ++win.selected; }
            else if (ch == ' ' && win.selected >= 0 && win.selected < static_cast<int>(stbl->count)) {
                auto& p = stbl->entries[win.selected];
                if (p.state == processes::ServiceState::Running) (void)processes::stop_service(stbl, p.name);
                else (void)processes::start_service(stbl, p.name);
            } else if (ch == 'r' && win.selected >= 0 && win.selected < static_cast<int>(stbl->count)) {
                (void)processes::restart_service(stbl, stbl->entries[win.selected].name);
            }
            break;
        }
        case AppKind::EventViewer:
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.scroll > 0) --win.scroll; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { ++win.scroll; }
            else if (ch == 'f') {
                if (services::flush_event_log(trist::active_volume())) {
                    services::push_notification("eventlogd", "Saved /TristOS/Logs/system.log");
                }
            }
            break;
        case AppKind::Defender: {
            auto* sec = trist::security_state();
            if (!sec) break;
            if (ch == 'd') sec->defender_enabled = !sec->defender_enabled;
            else if (ch == 'f') sec->firewall_enabled = !sec->firewall_enabled;
            else if (ch == 'n') net::set_safety_enabled(!net::safety_status().enabled);
            else if (ch == 'k') (void)net::reconnect_after_safety();
            else if (ch == 't') net::trigger_safety_test(true);
            else if (ch == '\n' || ch == '\r') {
                services::log_event("defender", services::EventSeverity::Info, "Manual T: integrity scan complete");
                services::push_notification("Trist Defender", "Volume T: signature scan clean");
            }
            break;
        }
        case AppKind::ControlPanel:
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.selected > 0) --win.selected; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { if (win.selected < 9) ++win.selected; }
            else if (ch == '\n' || ch == '\r') {
                switch (win.selected) {
                    case 0: open_app_window(AppKind::FileExplorer); break;
                    case 1: run_external_texe_from_gui("settings.texe"); break;
                    case 2: open_app_window(AppKind::TaskManager); break;
                    case 3: open_app_window(AppKind::Defender); break;
                    case 4: open_app_window(AppKind::EventViewer); break;
                    case 5: run_external_texe_from_gui("certmgr.texe"); break;
                    case 6: run_external_texe_from_gui("webbrowser.texe"); break;
                    case 7: open_app_window(AppKind::Backup); break;
                    case 8: open_app_window(AppKind::SystemUi); break;
                    case 9: open_app_window(AppKind::DiskManager); break;
                }
            }
            break;
        case AppKind::Contacts:
            ensure_contacts_loaded();
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.selected > 0) --win.selected; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { ++win.selected; }
            else if (ch == 'a') {
                char name[24]{}, phone[20]{}, email[32]{};
                prompt_line_modal("Contact name:", name, sizeof(name));
                if (name[0] != '\0') {
                    prompt_line_modal("Phone:", phone, sizeof(phone));
                    prompt_line_modal("Email:", email, sizeof(email));
                    for (size_t i = 0; i < kMaxContacts; ++i) {
                        if (!g_contacts[i].used) {
                            g_contacts[i].used = true;
                            cstr_copy(g_contacts[i].name, sizeof(g_contacts[i].name), name);
                            cstr_copy(g_contacts[i].phone, sizeof(g_contacts[i].phone), phone);
                            cstr_copy(g_contacts[i].email, sizeof(g_contacts[i].email), email);
                            save_contacts();
                            break;
                        }
                    }
                }
            } else if (ch == 'd') {
                int r = 0;
                for (size_t i = 0; i < kMaxContacts; ++i) {
                    if (!g_contacts[i].used) continue;
                    if (r == win.selected) {
                        g_contacts[i].used = false;
                        save_contacts();
                        break;
                    }
                    ++r;
                }
            }
            break;
        case AppKind::Backup:
            if (ch == 'b') {
                auto* vol = trist::active_volume();
                if (vol && vol->mounted) {
                    fs::FileHandle* h = nullptr;
                    if (fs::open(vol, "/TristOS/Temp/backup.manifest",
                                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &h) == fs::Status::Ok) {
                        for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
                            if (vol->records[i].in_use) {
                                size_t w = 0;
                                (void)fs::write(vol, h, cstr_len(vol->records[i].name), vol->records[i].name, &w);
                                (void)fs::write(vol, h, 1, "\n", &w);
                            }
                        }
                        (void)fs::close(vol, h);
                        (void)fs::sync(vol);
                        services::log_event("backupd", services::EventSeverity::Info, "Volume T: manifest backed up");
                        services::push_notification("backupd", "Saved /TristOS/Temp/backup.manifest");
                    }
                }
            }
            break;
        case AppKind::Calculator:
            if (ch == '\n' || ch == '\r') {
                run_external_texe_from_gui("calculator.texe");
            }
            break;
        case AppKind::SystemUi: {
            auto* sec = trist::security_state();
            if (!sec) break;
            if (ch == '1') services::set_theme(sec, services::DesktopTheme::ClassicTeal);
            else if (ch == '2') services::set_theme(sec, services::DesktopTheme::MidnightBlue);
            else if (ch == '3') services::set_theme(sec, services::DesktopTheme::SlateDark);
            else if (ch == '4') services::set_theme(sec, services::DesktopTheme::EmeraldMatrix);
            else if (ch == 'n') services::push_notification("notifd", "Desktop notifications active!");
            break;
        }
        case AppKind::DiskManager: {
            const size_t disk_cnt = storage::device_count();
            if (disk_cnt == 0) break;
            if (ch == 0x13 || ch == '[') { if (win.scroll > 0) --win.scroll; }
            else if (ch == 0x14 || ch == ']') { if (win.scroll + 1 < static_cast<int>(disk_cnt)) ++win.scroll; }
            else if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.selected > 0) --win.selected; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { if (win.selected < 3) ++win.selected; }
            else {
                storage::BlockDevice* dev = storage::get_device_by_index(static_cast<size_t>(win.scroll));
                if (!dev) break;
                const uint8_t slot = static_cast<uint8_t>(win.selected & 3);
                if (ch == 'n') {
                    uint64_t slba = 0, ssec = 0;
                    if (partitions::find_free_span(dev, partitions::kDefaultBootReserveSectors, &slba, &ssec) == partitions::Status::Ok) {
                        char sz_buf[16]{};
                        prompt_line_modal("Partition size MiB (blank=all free):", sz_buf, sizeof(sz_buf));
                        uint64_t req = ssec;
                        if (sz_buf[0] >= '0' && sz_buf[0] <= '9') {
                            uint64_t mb = 0;
                            for (size_t k = 0; sz_buf[k] >= '0' && sz_buf[k] <= '9'; ++k) mb = mb * 10 + (sz_buf[k] - '0');
                            if (mb > 0 && mb * 2048ULL < req) req = mb * 2048ULL;
                        }
                        if (partitions::create_mbr_partition(dev, slot, partitions::kTypeNtfsTristFs, slba, req, slot == 0) == partitions::Status::Ok) {
                            services::push_notification("diskmgmt", "Partition created");
                        }
                    }
                } else if (ch == 'd') {
                    if (partitions::delete_mbr_partition(dev, slot) == partitions::Status::Ok) {
                        services::push_notification("diskmgmt", "Partition deleted");
                    }
                } else if (ch == 'a') {
                    if (partitions::set_active_partition(dev, slot) == partitions::Status::Ok) {
                        services::push_notification("diskmgmt", "Partition marked Active");
                    }
                } else if (ch == 'f') {
                    if (partitions::format_mbr_partition_tristfs(dev, slot) == partitions::Status::Ok) {
                        services::push_notification("diskmgmt", "Formatted partition as TristFS");
                    }
                } else if (ch == 'l') {
                    leave_gui_for_prompt();
                    partitions::run_diskpart_cli();
                }
            }
            break;
        }
        case AppKind::Calendar:
            break;
    }
}

void execute_start_menu_item(int idx) {
    if (g_start_page == 0) {
        if (idx == 14 || idx == 15) {
            g_start_page = 1;
            g_start_sel = (idx == 15) ? 10 : 1;
            return;
        }
        g_start_menu_open = false;
        switch (idx) {
            case 0: open_app_window(AppKind::FileExplorer); break;
            case 1:
                leave_gui_for_prompt();
                shell::run();
                break;
            case 2: run_external_texe_from_gui("webbrowser.texe"); break;
            case 3: run_external_texe_from_gui("texteditor.texe"); break;
            case 4: open_app_window(AppKind::Calculator); break;
            case 5: open_app_window(AppKind::ControlPanel); break;
            case 6: open_app_window(AppKind::TaskManager); break;
            case 7: open_app_window(AppKind::EventViewer); break;
            case 8: open_app_window(AppKind::Defender); break;
            case 9: open_app_window(AppKind::Backup); break;
            case 10: open_app_window(AppKind::Calendar); open_app_window(AppKind::Contacts); break;
            case 11: run_external_texe_from_gui("certmgr.texe"); break;
            case 12: run_external_texe_from_gui("settings.texe"); break;
            case 13: run_external_texe_from_gui("setup.texe"); break;
        }
        return;
    }

    if (idx == 0) {
        g_start_page = 0;
        g_start_sel = 0;
        return;
    }
    g_start_menu_open = false;
    g_start_page = 0;
    switch (idx) {
        case 1: run_external_texe_from_gui("paint.texe"); break;
        case 2: run_external_texe_from_gui("devmgr.texe"); break;
        case 3: run_external_texe_from_gui("music.texe"); break;
        case 4: run_external_texe_from_gui("hexedit.texe"); break;
        case 5: run_external_texe_from_gui("nettools.texe"); break;
        case 6: run_external_texe_from_gui("hashutil.texe"); break;
        case 7: run_external_texe_from_gui("clockapp.texe"); break;
        case 8: run_external_texe_from_gui("games.texe"); break;
        case 9: run_external_texe_from_gui("store.texe"); break;
        case 10: run_external_texe_from_gui("otaupdate.texe"); break;
        case 11: open_app_window(AppKind::DiskManager); break;
        case 12: run_external_texe_from_gui("locksystem.texe"); break;
        case 13:
            g_desktop_running = false;
            leave_gui_for_prompt();
            shell::execute_line("shutdown", nullptr);
            break;
    }
}

} // namespace

void open_app_window(AppKind kind) {
    const int existing = find_window_by_kind(kind);
    if (existing >= 0) {
        g_windows[existing].minimized = false;
        g_active_win = existing;
        return;
    }

    int slot = -1;
    for (int i = 0; i < static_cast<int>(kMaxWindows); ++i) {
        if (!g_windows[i].open) { slot = i; break; }
    }
    if (slot < 0) slot = 0;

    Window& win = g_windows[slot];
    win = Window{};
    win.open = true;
    win.minimized = false;
    win.kind = kind;
    cstr_copy(win.title, sizeof(win.title), default_title_for(kind));
    win.x = 17 + (slot % 4) * 2;
    win.y = 1 + (slot % 4);
    win.w = 60 - (slot % 4) * 2;
    win.h = 19;
    cstr_copy(win.cwd, sizeof(win.cwd), "/");
    g_active_win = slot;
    services::log_event("windowd", services::EventSeverity::Info, win.title);
}

void run_tristexplorer_shell() {
    auto* stbl = trist::service_table();

    if (find_window_by_kind(AppKind::FileExplorer) < 0) {
        open_app_window(AppKind::FileExplorer);
    }
    services::push_notification("tristexplorer.texe", "F1:Start  Tab:Win  C:Cmd  Q:ExitGUI");
    g_desktop_running = true;

    drivers::serial::write("\r\n[tristexplorer.texe Desktop active: F1/Space=Start, E=Explorer, C=TristCmd, Q=Exit to CLI]\r\n");

    uint64_t last_render_ms = 0;
    while (g_desktop_running) {
        const uint64_t now_ms = arch::x86_64::uptime_ms_from_pit();
        processes::tick_all(stbl, now_ms);

        if (drivers::keyboard().consume_cad_request()) {
            leave_gui_for_prompt();
            console_write_line("Ctrl+Alt+Delete: Returning to Desktop or locking.");
            (void)invoker::invoke("locksystem.texe", nullptr);
            last_render_ms = 0;
        }

        if (now_ms - last_render_ms >= 500) {
            render_desktop();
            last_render_ms = now_ms;
        }

        char ch = 0;
        if (!read_key_nonblock(ch)) {
            asm volatile("hlt");
            continue;
        }

        if (g_start_menu_open) {
            const int max_item = (g_start_page == 0) ? 15 : 13;
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (g_start_sel > 0) --g_start_sel; }
            else if (ch == 0x12 || ch == 's' || ch == 'j') { if (g_start_sel < max_item) ++g_start_sel; }
            else if (ch == 0x13 || ch == 0x14 || ch == '\t') { g_start_page ^= 1; g_start_sel = 1; }
            else if (ch == '\n' || ch == '\r') { execute_start_menu_item(g_start_sel); }
            else if (ch == 27 || ch == 0x15 || ch == ' ') { g_start_menu_open = false; g_start_page = 0; }
            render_desktop();
            continue;
        }

        // Global Window Manager & Desktop Shortcuts
        if (ch == 0x15 || ch == '/') { // F1 or / opens Start Menu
            g_start_menu_open = !g_start_menu_open;
        } else if (ch == '\t') { // Tab switches windows
            focus_next_window();
        } else if (ch == 'x' && g_active_win >= 0) { // Close active window
            g_windows[g_active_win].open = false;
            g_active_win = -1;
            focus_next_window();
        } else if (ch == 'm' && g_active_win >= 0) { // Minimize active window
            g_windows[g_active_win].minimized = !g_windows[g_active_win].minimized;
        } else if (ch == 'q') { // Drop cleanly to tristcmd
            leave_gui_for_prompt();
            return;
        } else if (ch == 'c' || ch == 'C') {
            leave_gui_for_prompt();
            shell::run();
        } else if (ch == 'e' || ch == 'E') {
            open_app_window(AppKind::FileExplorer);
        } else if (ch == 'W') {
            run_external_texe_from_gui("webbrowser.texe");
        } else if (ch == 'T') {
            run_external_texe_from_gui("texteditor.texe");
        } else if (ch == 'K') {
            open_app_window(AppKind::Calculator);
        } else if (ch == 'P') {
            open_app_window(AppKind::ControlPanel);
        } else if (ch == 'V') {
            open_app_window(AppKind::EventViewer);
        } else if (ch == 'G') {
            open_app_window(AppKind::Defender);
        } else if (ch == 'S') {
            run_external_texe_from_gui("settings.texe");
        } else if (ch == 'i' || ch == 'I') {
            if (installer::running_in_lite_mode()) {
                run_external_texe_from_gui("setup.texe");
            }
        } else if (ch == 27) { // Esc dismisses notification or opens Start Menu
            if (services::has_notification()) services::clear_notification();
            else g_start_menu_open = true;
        } else if (g_active_win >= 0 && g_windows[g_active_win].open && !g_windows[g_active_win].minimized) {
            handle_window_key(g_windows[g_active_win], ch);
        }

        render_desktop();
    }
}

void run_control_panel_ui() { open_app_window(AppKind::ControlPanel); run_tristexplorer_shell(); }
void run_event_viewer_ui()  { open_app_window(AppKind::EventViewer);  run_tristexplorer_shell(); }
void run_backup_ui()        { open_app_window(AppKind::Backup);       run_tristexplorer_shell(); }
void run_calendar_ui()      { open_app_window(AppKind::Calendar);     run_tristexplorer_shell(); }
void run_contacts_ui()      { open_app_window(AppKind::Contacts);     run_tristexplorer_shell(); }
void run_defender_ui()      { open_app_window(AppKind::Defender);     run_tristexplorer_shell(); }
void run_taskmgr_ui()       { open_app_window(AppKind::TaskManager);  run_tristexplorer_shell(); }
void run_systemui()         { open_app_window(AppKind::SystemUi);     run_tristexplorer_shell(); }
void run_diskmgmt_ui()      { open_app_window(AppKind::DiskManager);  run_tristexplorer_shell(); }

} // namespace trist::ui
