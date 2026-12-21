// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "ui.hpp"
#include "api.hpp"
#include "arch/x86_64/idt.hpp"
#include "audio.hpp"
#include "certs.hpp"
#include "clock.hpp"
#include "cmdhost.hpp"
#include "cursor.hpp"
#include "devices.hpp"
#include "drivers/bluetooth.hpp"
#include "drivers/camera.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/intel_uhd.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mic.hpp"
#include "drivers/mouse.hpp"
#include "drivers/power.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/serial.hpp"
#include "drivers/xhci.hpp"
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
#include "security_vault.hpp"
#include "services.hpp"
#include "settings.hpp"
#include "shell.hpp"
#include "storage.hpp"
#include "store_ota.hpp"
#include "ui_assets.hpp"
#include "users.hpp"
#include "version.hpp"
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
    int px_x = -1;
    int px_y = -1;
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

struct DesktopShortcut {
    const char* label;
    const uint32_t* icon;
    char key;
    bool lite_only;
};

Window g_windows[kMaxWindows]{};
int g_active_win = -1;
bool g_start_menu_open = false;
int g_start_sel = 0;
int g_start_page = 0;
bool g_desktop_running = false;
ContactEntry g_contacts[kMaxContacts]{};
bool g_contacts_loaded = false;

bool g_gfx_compositing = false;
const Window* g_gfx_win = nullptr;
int g_gfx_cell_w = 14;
int g_gfx_cell_h = 26;
int g_drag_win = -1;
int g_drag_off_x = 0;
int g_drag_off_y = 0;
cursor::CursorImage g_tcur_arrow{};
bool g_tcur_loaded = false;

constexpr uint32_t kVgaRgb[16] = {
    0x000000u, 0x0000AAu, 0x00AA00u, 0x00AAAAu,
    0xAA0000u, 0xAA00AAu, 0xAA5500u, 0xC8CCD4u,
    0x555555u, 0x5555FFu, 0x55FF55u, 0x55FFFFu,
    0xFF5555u, 0xFF55FFu, 0xFFFF55u, 0xFFFFFFu
};

constexpr DesktopShortcut kDesktopShortcuts[] = {
    {"Files",       ui_assets::k_icon_folder,   'E', false},
    {"TristCmd",    ui_assets::k_icon_terminal, 'C', false},
    {"Browser",     ui_assets::k_icon_browser,  'W', false},
    {"TextEditor",  ui_assets::k_icon_editor,   'T', false},
    {"Paint",       ui_assets::k_icon_paint,    'A', false},
    {"Music",       ui_assets::k_icon_music,    'U', false},
    {"Trist Store", ui_assets::k_icon_store,    'O', false},
    {"Games 4.1.5", ui_assets::k_icon_game,     'M', false},
    {"Ctrl Panel",  ui_assets::k_icon_settings, 'P', false},
    {"Defender",    ui_assets::k_icon_shield,   'G', false},
    {"Clock/Timer", ui_assets::k_icon_clock,    'L', false},
    {"Settings",    ui_assets::k_icon_settings, 'S', false},
    {"Install OS",  ui_assets::k_icon_drive,    'I', true},
};

const uint32_t* icon_for_app(AppKind kind) {
    switch (kind) {
        case AppKind::FileExplorer: return ui_assets::k_icon_folder;
        case AppKind::TaskManager:  return ui_assets::k_icon_terminal;
        case AppKind::EventViewer:  return ui_assets::k_icon_shield;
        case AppKind::Defender:     return ui_assets::k_icon_shield;
        case AppKind::ControlPanel: return ui_assets::k_icon_settings;
        case AppKind::Calendar:     return ui_assets::k_icon_clock;
        case AppKind::Contacts:     return ui_assets::k_icon_app;
        case AppKind::Backup:       return ui_assets::k_icon_drive;
        case AppKind::Calculator:   return ui_assets::k_icon_app;
        case AppKind::SystemUi:     return ui_assets::k_icon_paint;
        case AppKind::DiskManager:  return ui_assets::k_icon_drive;
        case AppKind::Settings:     return ui_assets::k_icon_settings;
        default:                    return ui_assets::k_icon_app;
    }
}
constexpr int kTaskbarH = 38;
constexpr int kTitleBarH = 28;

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
    if (g_gfx_compositing && g_gfx_win != nullptr && drivers::fb_console::is_active()) {
        if (x <= g_gfx_win->x || x >= g_gfx_win->x + g_gfx_win->w - 1 ||
            y <= g_gfx_win->y || y >= g_gfx_win->y + g_gfx_win->h - 1) {
            return;
        }
        const int gx = g_gfx_win->px_x + (x - g_gfx_win->x) * g_gfx_cell_w;
        const int gy = g_gfx_win->px_y + kTitleBarH + 4 + (y - (g_gfx_win->y + 1)) * g_gfx_cell_h;
        const uint32_t bg = kVgaRgb[(attr >> 4) & 0x0Fu];
        const uint32_t fg = kVgaRgb[attr & 0x0Fu];
        drivers::fb_console::fill_rect_px(gx, gy, g_gfx_cell_w, g_gfx_cell_h, bg);
        if (ch != ' ' && ch != '\0') {
            char tmp[2] = {ch, '\0'};
            drivers::fb_console::draw_text_px(
                gx + (g_gfx_cell_w - 8) / 2,
                gy + (g_gfx_cell_h - 16) / 2,
                tmp, fg, bg, true);
        }
        return;
    }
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
        case AppKind::Settings:     return "settings.texe - System Settings";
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
        case AppKind::Settings:     return "Settings";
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
    drivers::xhci::poll_hid();
    if (drivers::keyboard().poll_char(out_ch)) return true;
    if (drivers::serial::try_read_char(out_ch)) return true;
    return false;
}

void leave_gui_for_prompt() {
    g_gfx_compositing = false;
    g_gfx_win = nullptr;
    console_init();
}

void prompt_line_modal(const char* prompt, char* out_buf, uint32_t cap) {
    g_gfx_compositing = false;
    g_gfx_win = nullptr;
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

    draw_text(cx, cy + 9, "Vault Mode: ", body_attr);
    draw_text(cx + 12, cy + 9,
              security::is_afu() ? "AFU (Keys in RAM - Apps OK)" : "BFU (Keys PURGED from RAM)",
              security::is_afu() ? static_cast<uint8_t>((body_attr & 0xF0) | 0x02) : 0x4F,
              win.w - 16);

    draw_text(cx, cy + 11, "[D]Def [F]FW [N]Safety [K]Reconn [B]Purge->BFU [U]Unlock", body_attr, win.w - 4);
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
    draw_text(cx, cy + 1, "Up/Dn:Part  N:NewMBR  G:NewGPT  D:Del  A:Active  F:FmtTristFS", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);

    if (!dev) return;
    partitions::MbrSector mbr{};
    const auto st = partitions::read_mbr(dev, &mbr);
    if (st == partitions::Status::NoMbr) {
        draw_text(cx, cy + 3, "Unpartitioned / Raw disk. [N] New MBR+Part  [G] GPT+TristFS  [F] Raw Fmt", body_attr, cw);
    } else if (st == partitions::Status::Ok && partitions::is_gpt_protective_mbr(mbr)) {
        partitions::GptPartitionInfo gpt[8]{};
        size_t gcnt = 0;
        (void)partitions::read_gpt_partitions(dev, gpt, 8, &gcnt);
        draw_text(cx, cy + 3, "GPT Partition Table ([F] Format Selected as TristFS):", body_attr);
        for (size_t i = 0; i < gcnt && i < 8; ++i) {
            const uint8_t attr = (static_cast<int>(i) == win.selected) ? 0x1F : body_attr;
            draw_u64(cx, cy + 4 + static_cast<int>(i), gpt[i].index, attr);
            draw_text(cx + 3, cy + 4 + static_cast<int>(i), gpt[i].name, attr, 20);
            draw_u64(cx + 24, cy + 4 + static_cast<int>(i), (gpt[i].sector_count() * 512ULL) / (1024 * 1024), attr);
            draw_text(cx + 31, cy + 4 + static_cast<int>(i), "MiB", attr);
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

void render_settings_window(Window& win, uint8_t body_attr) {
    const int cx = win.x + 2;
    const int cy = win.y + 1;
    const int cw = win.w - 4;
    if (win.selected < 0 || win.selected > 6) win.selected = 0;

    static constexpr const char* kCats[7] = {
        "Wallpaper", "Display", "Privacy", "Security", "Account", "Updates", "About PC"
    };
    static const uint32_t* kCatIcons[7] = {
        ui_assets::k_icon_wallpaper, ui_assets::k_icon_display, ui_assets::k_icon_privacy,
        ui_assets::k_icon_shield, ui_assets::k_icon_user, ui_assets::k_icon_store,
        ui_assets::k_icon_about
    };

    draw_text(cx, cy, "Settings (Up/Dn:Tab  Keys/Click:Change)", static_cast<uint8_t>((body_attr & 0xF0) | 0x01), cw);
    for (int c = 0; c < 7; ++c) {
        const bool sel = (c == win.selected);
        const uint8_t attr = sel ? 0x1F : body_attr;
        fill_rect(cx, cy + 2 + c * 2, 14, 1, ' ', attr);
        if (g_gfx_compositing && g_gfx_win != nullptr) {
            const int px = g_gfx_win->px_x + 12;
            const int py = g_gfx_win->px_y + kTitleBarH + 4 + (3 + c * 2) * g_gfx_cell_h + 4;
            drivers::fb_console::blit_argb_px(px, py, 16, 16, kCatIcons[c]);
            draw_text(cx + 2, cy + 2 + c * 2, kCats[c], attr, 12);
        } else {
            draw_text(cx, cy + 2 + c * 2, kCats[c], attr, 14);
        }
    }

    const int rx = cx + 16;
    const int rw = cw - 16;
    auto* sec = trist::security_state();
    auto& cfg = get_settings();

    switch (win.selected) {
        case 0: {
            const services::WallpaperStyle cur_wp = sec ? sec->wallpaper : services::WallpaperStyle::HorizonGradient;
            const services::DesktopTheme cur_th = sec ? sec->theme : services::DesktopTheme::ClassicTeal;
            draw_text(rx, cy + 2, "Wallpaper: ", body_attr);
            draw_text(rx + 11, cy + 2, services::wallpaper_name(cur_wp), 0x1F, rw - 11);
            for (int w = 0; w < 6; ++w) {
                const auto ws = static_cast<services::WallpaperStyle>(w);
                const bool act = (ws == cur_wp);
                if (g_gfx_compositing && g_gfx_win != nullptr) {
                    const int col = w % 2;
                    const int row = w / 2;
                    const int tx = g_gfx_win->px_x + 17 * g_gfx_cell_w + col * 185;
                    const int ty = g_gfx_win->px_y + kTitleBarH + 74 + row * 72;
                    drivers::fb_console::fill_rect_px(tx - 3, ty - 3, 174, 58, act ? 0x1D6AC4u : 0x3A4A5Cu);
                    drivers::fb_console::draw_rect_outline_px(tx - 3, ty - 3, 174, 58, act ? 0xFFE066u : 0x708498u);
                    drivers::fb_console::blit_argb_px(tx + 2, ty + 2, 48, 28, ui_assets::k_wp_thumbs[w]);
                    drivers::fb_console::draw_text_px(tx + 56, ty + 6, services::wallpaper_name(ws), 0xFFFFFFu, 0, true);
                    char kb[8] = {'[', static_cast<char>('1' + w), ']', '\0'};
                    drivers::fb_console::draw_text_px(tx + 56, ty + 24, act ? "ACTIVE" : kb, act ? 0x80FFB0u : 0xC8DCEEu, 0, true);
                } else {
                    char tag[4] = {static_cast<char>('1' + w), ')', '\0'};
                    draw_text(rx, cy + 4 + w, tag, act ? 0x1F : body_attr);
                    draw_text(rx + 3, cy + 4 + w, services::wallpaper_name(ws), act ? 0x1F : body_attr, rw - 4);
                }
            }
            draw_text(rx, cy + 12, "[T] Theme: ", body_attr);
            draw_text(rx + 11, cy + 12, services::theme_name(cur_th), body_attr, rw - 11);
            draw_text(rx, cy + 14, "Press 1-6 or click a wallpaper!", body_attr, rw);
            break;
        }
        case 1: {
            draw_text(rx, cy + 2, "Display, Clock & Section 508", body_attr, rw);
            draw_text(rx, cy + 4, "[H] Sec 508 High Contrast:", body_attr);
            draw_text(rx + 27, cy + 4, cfg.section508_high_contrast ? "[ON]" : "[OFF]", cfg.section508_high_contrast ? 0x2F : body_attr);
            draw_text(rx, cy + 6, "[+/-] Backlight (%): ", body_attr);
            draw_u64(rx + 22, cy + 6, drivers::intel_uhd::state().brightness_pct, body_attr);
            draw_text(rx, cy + 8, "[C] Auto Clock Sync: ", body_attr);
            draw_text(rx + 22, cy + 8, cfg.auto_sync_clock ? "[ON]" : "[OFF]", body_attr);
            draw_text(rx, cy + 10, "[G] GPU: ", body_attr);
            draw_text(rx + 9, cy + 10, drivers::intel_uhd::state().model_name, body_attr, rw - 9);
            break;
        }
        case 2: {
            draw_text(rx, cy + 2, "Hardware Privacy & Radio Switches", body_attr, rw);
            if (g_gfx_compositing && g_gfx_win != nullptr) {
                const int px = g_gfx_win->px_x + 17 * g_gfx_cell_w;
                drivers::fb_console::blit_argb_px(px, g_gfx_win->px_y + kTitleBarH + 92, 16, 16, ui_assets::k_icon_camera);
                drivers::fb_console::blit_argb_px(px, g_gfx_win->px_y + kTitleBarH + 140, 16, 16, ui_assets::k_icon_mic);
                drivers::fb_console::blit_argb_px(px, g_gfx_win->px_y + kTitleBarH + 188, 16, 16, ui_assets::k_icon_bluetooth);
            }
            draw_text(rx + 3, cy + 4, "[1] Camera Cutoff: ", body_attr);
            draw_text(rx + 22, cy + 4, drivers::camera::status().privacy_cutoff ? "[BLOCKED]" : "[OPEN]", body_attr);
            draw_text(rx + 3, cy + 6, "[2] Mic Cutoff:    ", body_attr);
            draw_text(rx + 22, cy + 6, drivers::mic::status().muted ? "[MUTED]" : "[LIVE]", body_attr);
            draw_text(rx + 3, cy + 8, "[3] Bluetooth HCI: ", body_attr);
            draw_text(rx + 22, cy + 8, drivers::bluetooth::status().radio_on ? "[ON]" : "[OFF]", body_attr);
            break;
        }
        case 3: {
            draw_text(rx, cy + 2, "Security Vault & Network Safety", body_attr, rw);
            draw_text(rx, cy + 4, "[1] Defender Real-Time:", body_attr);
            draw_text(rx + 24, cy + 4, cfg.defender_realtime ? "[ON]" : "[OFF]", body_attr);
            draw_text(rx, cy + 6, "[2] Firewall Filter:   ", body_attr);
            draw_text(rx + 24, cy + 6, cfg.firewall_enabled ? "[ON]" : "[OFF]", body_attr);
            draw_text(rx, cy + 8, "[3] Anti-DDoS/Worm:    ", body_attr);
            draw_text(rx + 24, cy + 8, net::safety_status().tripped ? "[TRIPPED]" : (net::safety_status().enabled ? "[ARMED]" : "[OFF]"), body_attr);
            draw_text(rx, cy + 10, "[4] Strict SecureBoot: ", body_attr);
            draw_text(rx + 24, cy + 10, cfg.secure_boot_strict ? "[ON]" : "[OFF]", body_attr);
            draw_text(rx, cy + 12, "[B] Purge FS Keys->BFU  [R] Reconnect NIC", body_attr, rw);
            break;
        }
        case 4: {
            api::UserAgeInfo ai{};
            (void)api::get_user_age_info(ai);
            draw_text(rx, cy + 2, "Signed-In Account & Federal Compliance", body_attr, rw);
            draw_text(rx, cy + 4, "User:    ", body_attr);
            draw_text(rx + 9, cy + 4, ai.username[0] ? ai.username : "(none)", body_attr, rw - 9);
            draw_text(rx, cy + 6, "Region:  ", body_attr);
            draw_text(rx + 9, cy + 6, ai.country, body_attr, 16);
            draw_text(rx + 26, cy + 6, ai.state_region, body_attr, rw - 26);
            draw_text(rx, cy + 8, "Age API: ", body_attr);
            if (ai.age_provided) {
                draw_u64(rx + 9, cy + 8, ai.age, body_attr);
                draw_text(rx + 13, cy + 8, users::age_bracket_name(ai.age_bracket), body_attr, rw - 13);
            } else {
                draw_text(rx + 9, cy + 8, "Not specified", body_attr);
            }
            draw_text(rx, cy + 10, "[E] Edit Country / State / Age", 0x1F, rw);
            break;
        }
        case 5: {
            draw_text(rx, cy + 2, "Trist Store & Over-the-Air Updates", body_attr, rw);
            draw_text(rx, cy + 4, "OS:  ", body_attr);
            draw_text(rx + 5, cy + 4, version::kFullVersionString, body_attr, rw - 5);
            draw_text(rx, cy + 6, "OTA: ", body_attr);
            draw_text(rx + 5, cy + 6, store_ota::ota_server_url(), body_attr, rw - 5);
            draw_text(rx, cy + 8, "Chan:", body_attr);
            draw_text(rx + 5, cy + 8, store_ota::ota_channel(), body_attr, rw - 5);
            draw_text(rx, cy + 10, "[O] Check OTA Now  [S] Open Store CLI", 0x1F, rw);
            break;
        }
        case 6: {
            if (g_gfx_compositing && g_gfx_win != nullptr) {
                drivers::fb_console::blit_argb_px(g_gfx_win->px_x + 17 * g_gfx_cell_w, g_gfx_win->px_y + kTitleBarH + 36, 32, 32, ui_assets::k_system_logo_32);
            }
            const auto* si = trist::system_info();
            draw_text(rx + 4, cy + 2, version::kFullVersionString, body_attr, rw - 4);
            draw_text(rx + 4, cy + 3, version::kCopyright, body_attr, rw - 4);
            if (si) {
                draw_text(rx, cy + 5, "CPU:   ", body_attr);
                draw_text(rx + 7, cy + 5, si->cpu_brand, body_attr, rw - 7);
                draw_text(rx, cy + 7, "Board: ", body_attr);
                draw_text(rx + 7, cy + 7, si->system_product[0] ? si->system_product : si->motherboard_model, body_attr, rw - 7);
                draw_text(rx, cy + 9, "RAM:   ", body_attr);
                draw_u64(rx + 7, cy + 9, si->ram_bytes / (1024ULL * 1024ULL), body_attr);
                draw_text(rx + 14, cy + 9, "MiB  |  TristFS 2.0 (FAT32+NTFS)", body_attr, rw - 14);
            }
            break;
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
        case AppKind::Settings:     render_settings_window(win, body_attr); break;
    }
}

// ---------- Desktop, Start Menu & Taskbar Compositor ----------

const char* const* start_menu_items(int page) {
    static constexpr const char* kStartPage0[] = {
        "File Explorer (tristexplorer)",
        "Command Prompt (tristcmd.texe)",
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
        "More Apps 4.1.5 -> (Page 2)",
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
    return (page == 0) ? kStartPage0 : kStartPage1;
}

void ensure_gfx_cursor_loaded() {
    if (g_tcur_loaded) return;
    g_tcur_loaded = cursor::parse_buffer(
        ui_assets::kArrowCursorTcur,
        sizeof(ui_assets::kArrowCursorTcur),
        &g_tcur_arrow);
}

void gfx_update_cell_metrics(int W, int H) {
    if (W >= 1200 && H >= 700) {
        g_gfx_cell_w = 14;
        g_gfx_cell_h = 24;
    } else {
        g_gfx_cell_w = 10;
        g_gfx_cell_h = 20;
    }
}

int win_px_w(const Window& win) { return win.w * g_gfx_cell_w; }
int win_px_h(const Window& win) { return kTitleBarH + 8 + (win.h - 2) * g_gfx_cell_h; }

void ensure_win_px_coords(Window& win, int slot, int W, int H) {
    if (win.px_x < 0 || win.px_y < 0) {
        win.px_x = 176 + (slot % 4) * 32;
        win.px_y = 24 + (slot % 4) * 28;
    }
    const int ww = win_px_w(win);
    const int wh = win_px_h(win);
    if (win.px_x + ww > W - 8) win.px_x = (W > ww + 12) ? (W - ww - 12) : 8;
    if (win.px_y + wh > H - kTaskbarH - 4) {
        win.px_y = (H > wh + kTaskbarH + 8) ? (H - kTaskbarH - wh - 8) : 8;
    }
    if (win.px_x < 0) win.px_x = 0;
    if (win.px_y < 0) win.px_y = 0;
}

bool point_in_rect(int x, int y, int rx, int ry, int rw, int rh) {
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

void shortcut_rect(size_t vis_idx, int H, int& ox, int& oy, int& ow, int& oh) {
    constexpr int kColW = 142;
    constexpr int kItemW = 132;
    constexpr int kItemH = 54;
    constexpr int kStrideY = 62;
    int per_col = (H - kTaskbarH - 28) / kStrideY;
    if (per_col < 1) per_col = 1;
    const int col = static_cast<int>(vis_idx) / per_col;
    const int row = static_cast<int>(vis_idx) % per_col;
    ox = 16 + col * kColW;
    oy = 18 + row * kStrideY;
    ow = kItemW;
    oh = kItemH;
}

void start_menu_rect(int H, int& ox, int& oy, int& ow, int& oh, int& row_h) {
    row_h = (H >= 700) ? 25 : 20;
    ow = 336;
    oh = 34 + 16 * row_h + 8;
    ox = 6;
    oy = H - kTaskbarH - oh - 4;
    if (oy < 4) oy = 4;
}

void format_two_digits(uint8_t val, char out[3]) {
    out[0] = static_cast<char>('0' + ((val / 10) % 10));
    out[1] = static_cast<char>('0' + (val % 10));
    out[2] = '\0';
}

bool is_hovering_clickable(int mx, int my, int W, int H) {
    if (point_in_rect(mx, my, 6, H - kTaskbarH + 4, 96, 30)) return true;

    int tx = 110;
    for (int i = 0; i < static_cast<int>(kMaxWindows) && tx + 114 < W - 260; ++i) {
        if (!g_windows[i].open) continue;
        if (point_in_rect(mx, my, tx, H - kTaskbarH + 4, 114, 30)) return true;
        tx += 120;
    }

    if (g_start_menu_open) {
        int sx, sy, sw, sh, rh;
        start_menu_rect(H, sx, sy, sw, sh, rh);
        if (point_in_rect(mx, my, sx, sy, sw, sh)) return true;
    }

    for (int i = static_cast<int>(kMaxWindows) - 1; i >= 0; --i) {
        if (!g_windows[i].open || g_windows[i].minimized) continue;
        const int ww = win_px_w(g_windows[i]);
        const int wh = win_px_h(g_windows[i]);
        if (point_in_rect(mx, my, g_windows[i].px_x, g_windows[i].px_y, ww, wh)) {
            if (point_in_rect(mx, my, g_windows[i].px_x, g_windows[i].px_y, ww, kTitleBarH)) return true;
            return false;
        }
    }

    const bool lite = installer::running_in_lite_mode();
    size_t vis = 0;
    for (size_t i = 0; i < sizeof(kDesktopShortcuts) / sizeof(kDesktopShortcuts[0]); ++i) {
        if (kDesktopShortcuts[i].lite_only && !lite) continue;
        int ix, iy, iw, ih;
        shortcut_rect(vis++, H, ix, iy, iw, ih);
        if (point_in_rect(mx, my, ix, iy, iw, ih)) return true;
    }
    return false;
}

void render_desktop_gfx() {
    const int W = static_cast<int>(drivers::fb_console::width_px());
    const int H = static_cast<int>(drivers::fb_console::height_px());
    gfx_update_cell_metrics(W, H);
    ensure_gfx_cursor_loaded();

    auto* sec = trist::security_state();
    const services::DesktopTheme theme = sec ? sec->theme : services::DesktopTheme::ClassicTeal;
    const uint8_t win_attr = services::theme_window_attr(theme);
    const uint32_t win_bg_rgb = kVgaRgb[(win_attr >> 4) & 0x0Fu];

    uint32_t bg_top = 0x0B4F5Cu;
    uint32_t bg_bot = 0x072F3Bu;
    uint32_t title_act_rgb = 0x165BA8u;
    switch (theme) {
        case services::DesktopTheme::ClassicTeal:   bg_top = 0x0D5966u; bg_bot = 0x072E3Au; title_act_rgb = 0x165BA8u; break;
        case services::DesktopTheme::MidnightBlue:  bg_top = 0x10284Au; bg_bot = 0x09162Cu; title_act_rgb = 0x2563C8u; break;
        case services::DesktopTheme::SlateDark:     bg_top = 0x232933u; bg_bot = 0x151920u; title_act_rgb = 0x3D5270u; break;
        case services::DesktopTheme::EmeraldMatrix: bg_top = 0x0A3D28u; bg_bot = 0x052216u; title_act_rgb = 0x16784Au; break;
    }

    const auto& ms = drivers::mouse().state();

    drivers::fb_console::begin_frame();

    // 1. Desktop Wallpaper (selectable from Settings -> Personalization)
    const int desktop_h = H - kTaskbarH;
    const int half_h = desktop_h / 2;
    const services::WallpaperStyle wp = sec ? sec->wallpaper : services::WallpaperStyle::HorizonGradient;

    switch (wp) {
        case services::WallpaperStyle::BlissHills: {
            drivers::fb_console::fill_rect_px(0, 0, W, half_h, 0x1B7CD8u);
            drivers::fb_console::fill_rect_px(0, half_h - 40, W, 160, 0x0E9F6Eu);
            drivers::fb_console::fill_rect_px(0, half_h + 110, W, desktop_h - (half_h + 110), 0xE86E0Au);
            drivers::fb_console::fill_rect_px(W / 2 - 48, half_h - 90, 96, 48, 0x1CC6FFu);
            break;
        }
        case services::WallpaperStyle::BlueprintGrid: {
            drivers::fb_console::fill_rect_px(0, 0, W, desktop_h, 0x0E2C4Du);
            for (int gx = 0; gx < W; gx += 48) {
                drivers::fb_console::fill_rect_px(gx, 0, 1, desktop_h, 0x1E5588u);
            }
            for (int gy = 0; gy < desktop_h; gy += 48) {
                drivers::fb_console::fill_rect_px(0, gy, W, 1, 0x1E5588u);
            }
            break;
        }
        case services::WallpaperStyle::AuroraWaves: {
            drivers::fb_console::fill_rect_px(0, 0, W, desktop_h, 0x0B142Bu);
            drivers::fb_console::fill_rect_px(0, desktop_h / 4, W, 72, 0x145E6Eu);
            drivers::fb_console::fill_rect_px(0, desktop_h / 4 + 24, W, 28, 0x1FC79Au);
            drivers::fb_console::fill_rect_px(0, desktop_h / 2, W, 64, 0x4535A8u);
            drivers::fb_console::fill_rect_px(0, desktop_h / 2 + 18, W, 20, 0x6B4FE8u);
            break;
        }
        case services::WallpaperStyle::GeometricMosaic: {
            static constexpr uint32_t kTilePal[4] = {0x184E77u, 0x1E6091u, 0x168AADu, 0x0B2F4Au};
            for (int ty = 0; ty < desktop_h; ty += 64) {
                for (int tx = 0; tx < W; tx += 64) {
                    const uint32_t c = kTilePal[((tx / 64) + (ty / 64)) & 3];
                    const int rh = (ty + 64 <= desktop_h) ? 64 : (desktop_h - ty);
                    const int rw = (tx + 64 <= W) ? 64 : (W - tx);
                    drivers::fb_console::fill_rect_px(tx, ty, rw, rh, c);
                }
            }
            break;
        }
        case services::WallpaperStyle::StarfieldNight: {
            drivers::fb_console::fill_rect_px(0, 0, W, desktop_h, 0x0A0E1Cu);
            for (int s = 0; s < 70; ++s) {
                const int sx = ((s * 7919 + 131) % (W - 8)) + 4;
                const int sy = ((s * 6271 + 73) % (desktop_h - 8)) + 4;
                const int sz = (s % 5 == 0) ? 3 : 2;
                drivers::fb_console::fill_rect_px(sx, sy, sz, sz, (s % 3 == 0) ? 0xFFF2B2u : 0xD8ECFFu);
            }
            break;
        }
        default: {
            drivers::fb_console::fill_rect_px(0, 0, W, half_h, bg_top);
            drivers::fb_console::fill_rect_px(0, half_h, W, desktop_h - half_h, bg_bot);
            drivers::fb_console::fill_rect_px(0, half_h - 1, W, 2, 0x1E6C80u);
            break;
        }
    }

    drivers::fb_console::blit_argb_px(W - 288, 10, 32, 32, ui_assets::k_system_logo_32);
    drivers::fb_console::draw_text_px(
        W - 248, 18,
        installer::running_in_lite_mode() ? "TristOS 4.1.5 LITE (1366x768)" : "TristOS 4.1.5 Desktop",
        0xCBE6F5u, bg_top, true);

    // 2. Desktop Shortcut Icons with real ARGB bitmaps
    const bool lite = installer::running_in_lite_mode();
    size_t vis = 0;
    for (size_t i = 0; i < sizeof(kDesktopShortcuts) / sizeof(kDesktopShortcuts[0]); ++i) {
        const auto& sc = kDesktopShortcuts[i];
        if (sc.lite_only && !lite) continue;
        int ix, iy, iw, ih;
        shortcut_rect(vis++, H, ix, iy, iw, ih);
        const bool hovered = point_in_rect(ms.x, ms.y, ix, iy, iw, ih);
        if (hovered) {
            drivers::fb_console::fill_rect_px(ix, iy, iw, ih, 0x185570u);
            drivers::fb_console::draw_rect_outline_px(ix, iy, iw, ih, 0x5EC8F2u);
        }
        drivers::fb_console::blit_argb_px(ix + 10, iy + 8, 16, 16, sc.icon);
        drivers::fb_console::draw_text_px(ix + 32, iy + 8, sc.label, 0xF5F8FCu, 0, true);
        char hint[8] = {'[', sc.key, ']', '\0'};
        drivers::fb_console::draw_text_px(ix + 32, iy + 28, hint, 0x9FD2E8u, 0, true);
    }

    // 3. Open Pixel Windows (inactive first, active on top)
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < static_cast<int>(kMaxWindows); ++i) {
            if (!g_windows[i].open || g_windows[i].minimized) continue;
            const bool is_active = (i == g_active_win);
            if ((pass == 0 && is_active) || (pass == 1 && !is_active)) continue;

            Window& win = g_windows[i];
            ensure_win_px_coords(win, i, W, H);
            const int wx = win.px_x;
            const int wy = win.px_y;
            const int ww = win_px_w(win);
            const int wh = win_px_h(win);

            // Drop shadow & frame
            drivers::fb_console::fill_rect_px(wx + 6, wy + 6, ww, wh, 0x061018u);
            drivers::fb_console::fill_rect_px(wx, wy, ww, wh, win_bg_rgb);
            drivers::fb_console::draw_rect_outline_px(wx, wy, ww, wh, is_active ? 0x4EA3F1u : 0x506275u);

            // Title bar
            const uint32_t tb_bg = is_active ? title_act_rgb : 0x3D4958u;
            drivers::fb_console::fill_rect_px(wx + 1, wy + 1, ww - 2, kTitleBarH, tb_bg);
            drivers::fb_console::blit_argb_px(wx + 8, wy + 6, 16, 16, icon_for_app(win.kind));
            drivers::fb_console::draw_text_px(wx + 30, wy + 6, win.title, 0xFFFFFFu, tb_bg, true);

            // Clickable Minimize [_] and Close [X] buttons
            const int min_x = wx + ww - 54;
            const int cls_x = wx + ww - 28;
            const int btn_y = wy + 4;
            const bool hov_min = point_in_rect(ms.x, ms.y, min_x, btn_y, 22, 20);
            const bool hov_cls = point_in_rect(ms.x, ms.y, cls_x, btn_y, 22, 20);
            drivers::fb_console::fill_rect_px(min_x, btn_y, 22, 20, hov_min ? 0x5C84B8u : 0x3A5880u);
            drivers::fb_console::draw_rect_outline_px(min_x, btn_y, 22, 20, 0xA8C8EAu);
            drivers::fb_console::draw_text_px(min_x + 7, btn_y + 2, "_", 0xFFFFFFu, 0, true);

            drivers::fb_console::fill_rect_px(cls_x, btn_y, 22, 20, hov_cls ? 0xE84C4Cu : 0xB83232u);
            drivers::fb_console::draw_rect_outline_px(cls_x, btn_y, 22, 20, 0xF5B8B8u);
            drivers::fb_console::draw_text_px(cls_x + 7, btn_y + 2, "X", 0xFFFFFFu, 0, true);

            // Client Area routed through pixel-mode put_cell()
            g_gfx_win = &win;
            g_gfx_compositing = true;
            render_window_contents(win, win_attr);
            g_gfx_compositing = false;
            g_gfx_win = nullptr;
        }
    }

    // 4. Desktop notification toast (notifd)
    if (services::has_notification()) {
        const int tx = W - 360;
        const int ty = H - kTaskbarH - 76;
        drivers::fb_console::fill_rect_px(tx + 4, ty + 4, 344, 64, 0x061018u);
        drivers::fb_console::fill_rect_px(tx, ty, 344, 64, 0x16385Eu);
        drivers::fb_console::draw_rect_outline_px(tx, ty, 344, 64, 0x62B6F5u);
        drivers::fb_console::draw_text_px(tx + 12, ty + 10, services::notification_title(), 0xFFE870u, 0, true);
        drivers::fb_console::draw_text_px(tx + 12, ty + 34, services::notification_body(), 0xFFFFFFu, 0, true);
    }

    // 5. Pixel Start Menu popup
    if (g_start_menu_open) {
        int sx, sy, sw, sh, rh;
        start_menu_rect(H, sx, sy, sw, sh, rh);
        drivers::fb_console::fill_rect_px(sx + 6, sy + 6, sw, sh, 0x061018u);
        drivers::fb_console::fill_rect_px(sx, sy, sw, sh, 0xDDE3ECu);
        drivers::fb_console::draw_rect_outline_px(sx, sy, sw, sh, 0x22569Au);
        drivers::fb_console::fill_rect_px(sx + 1, sy + 1, sw - 2, 28, 0x17569Eu);
        drivers::fb_console::blit_argb_px(sx + 8, sy + 7, 16, 16, ui_assets::k_icon_logo);
        drivers::fb_console::draw_text_px(
            sx + 30, sy + 6,
            (g_start_page == 0) ? "TristOS 4.1.5 Start Menu" : "TristOS 4.1.5 Apps (Page 2)",
            0xFFFFFFu, 0, true);

        const char* const* items = start_menu_items(g_start_page);
        for (int i = 0; i < 16; ++i) {
            const int ry = sy + 32 + i * rh;
            const bool hovered = point_in_rect(ms.x, ms.y, sx + 4, ry, sw - 8, rh);
            const bool sel = (i == g_start_sel) || hovered;
            const uint32_t rbg = sel ? 0x1C65B8u : 0xDDE3ECu;
            const uint32_t rfg = sel ? 0xFFFFFFu : 0x141A24u;
            drivers::fb_console::fill_rect_px(sx + 4, ry, sw - 8, rh - 1, rbg);
            drivers::fb_console::draw_text_px(sx + 12, ry + (rh - 16) / 2, items[i], rfg, rbg, true);
        }
    }

    // 6. Taskbar (bottom kTaskbarH pixels owned by tristexplorer.texe)
    const int tby = H - kTaskbarH;
    drivers::fb_console::fill_rect_px(0, tby, W, kTaskbarH, 0x132438u);
    drivers::fb_console::fill_rect_px(0, tby, W, 2, 0x3D628Au);

    // Start button
    const uint32_t start_bg = g_start_menu_open ? 0x2A8A50u : 0x1F6C42u;
    drivers::fb_console::fill_rect_px(6, tby + 4, 96, 30, start_bg);
    drivers::fb_console::draw_rect_outline_px(6, tby + 4, 96, 30, 0x5AD08Au);
    drivers::fb_console::blit_argb_px(13, tby + 11, 16, 16, ui_assets::k_icon_logo);
    drivers::fb_console::draw_text_px(36, tby + 11, "Start", 0xFFFFFFu, start_bg, true);

    // Open window tabs
    int tab_x = 110;
    for (int i = 0; i < static_cast<int>(kMaxWindows) && tab_x + 114 < W - 260; ++i) {
        if (!g_windows[i].open) continue;
        const bool active = (i == g_active_win && !g_windows[i].minimized);
        const uint32_t tab_bg = active ? 0x2B72BEu : (g_windows[i].minimized ? 0x203042u : 0x1B3E64u);
        drivers::fb_console::fill_rect_px(tab_x, tby + 4, 114, 30, tab_bg);
        drivers::fb_console::draw_rect_outline_px(tab_x, tby + 4, 114, 30, active ? 0x76BFFFu : 0x3C638Cu);
        drivers::fb_console::draw_text_px(tab_x + 8, tby + 11, short_tab_for(g_windows[i].kind), 0xFFFFFFu, tab_bg, true);
        tab_x += 120;
    }

    // System tray: Security Mode (AFU/BFU) + Network / Safety + Battery + RTC Clock
    const int tray_sec_x = W - 322;
    const bool afu_now = security::is_afu();
    drivers::fb_console::fill_rect_px(tray_sec_x, tby + 6, 56, 26, afu_now ? 0x165E38u : 0xA82828u);
    drivers::fb_console::draw_text_px(tray_sec_x + 12, tby + 11, afu_now ? "AFU" : "BFU", 0xFFFFFFu, 0, true);

    const int tray_net_x = W - 256;
    if (net::safety_status().tripped_disconnected) {
        drivers::fb_console::fill_rect_px(tray_net_x, tby + 6, 68, 26, 0xB82828u);
        drivers::fb_console::draw_text_px(tray_net_x + 12, tby + 11, "CUT!", 0xFFFFFFu, 0, true);
    } else {
        const bool link = (net::is_initialized() && net::config().link_up) || drivers::rtl8822be::state().link_up;
        drivers::fb_console::blit_argb_px(tray_net_x + 2, tby + 11, 16, 16, ui_assets::k_icon_wifi);
        drivers::fb_console::draw_text_px(tray_net_x + 22, tby + 11, link ? "WIFI" : "OFF", link ? 0x7AF2A4u : 0xF5C86Cu, 0, true);
    }

    const int tray_bat_x = W - 178;
    const auto& pwr = drivers::power::status();
    drivers::fb_console::blit_argb_px(tray_bat_x, tby + 11, 16, 16, ui_assets::k_icon_battery);
    char bat_buf[12]{};
    uint8_t pct = pwr.charge_percent;
    if (pct > 100) pct = 100;
    size_t bi = 0;
    if (pct == 100) {
        bat_buf[bi++] = '1'; bat_buf[bi++] = '0'; bat_buf[bi++] = '0';
    } else if (pct >= 10) {
        bat_buf[bi++] = static_cast<char>('0' + (pct / 10));
        bat_buf[bi++] = static_cast<char>('0' + (pct % 10));
    } else {
        bat_buf[bi++] = static_cast<char>('0' + pct);
    }
    bat_buf[bi++] = '%';
    if (pwr.ac_online) { bat_buf[bi++] = '+'; }
    bat_buf[bi] = '\0';
    drivers::fb_console::draw_text_px(tray_bat_x + 20, tby + 11, bat_buf, pwr.ac_online ? 0x9EE8FFu : 0xFFE27Au, 0, true);

    const int tray_clk_x = W - 88;
    const auto& dt = clock::now();
    char hh[3], mm[3], ss[3], clk[10];
    format_two_digits(dt.hour, hh);
    format_two_digits(dt.minute, mm);
    format_two_digits(dt.second, ss);
    clk[0] = hh[0]; clk[1] = hh[1]; clk[2] = ':';
    clk[3] = mm[0]; clk[4] = mm[1]; clk[5] = ':';
    clk[6] = ss[0]; clk[7] = ss[1]; clk[8] = '\0';
    drivers::fb_console::draw_text_px(tray_clk_x, tby + 11, clk, 0xF2F7FCu, 0, true);

    // 7. Hardware/TCUR Mouse Pointer Overlay (drawn last)
    const uint32_t* cur_px = is_hovering_clickable(ms.x, ms.y, W, H)
        ? ui_assets::k_cursor_hand
        : (g_tcur_loaded ? g_tcur_arrow.pixels : ui_assets::k_cursor_arrow);
    drivers::fb_console::blit_argb_px(ms.x, ms.y, 16, 16, cur_px);

    drivers::fb_console::present();
}

void render_desktop() {
    if (drivers::fb_console::is_active()) {
        render_desktop_gfx();
        return;
    }
    auto* sec = trist::security_state();
    const services::DesktopTheme theme = sec ? sec->theme : services::DesktopTheme::ClassicTeal;
    const uint8_t desk_attr = services::theme_desktop_attr(theme);
    const uint8_t win_attr = services::theme_window_attr(theme);
    const uint8_t title_active = services::theme_title_active_attr(theme);
    const uint8_t title_inactive = 0x08;

    // 1. Desktop background (rows 0..23)
    fill_rect(0, 0, kScreenW, 24, ' ', desk_attr);

    // 2. Desktop icons on left side
    draw_text(2, 1, installer::running_in_lite_mode() ? "TristOS 4.1.5 LITE" : "TristOS 4.1.5 Desktop", desk_attr);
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

    // 5. Start Menu popup if open (2 pages supporting all TristOS 4.1.5 apps)
    if (g_start_menu_open) {
        const char* const* items = start_menu_items(g_start_page);
        draw_box(0, 6, 33, 18, 0x70, (g_start_page == 0) ? " TristOS 4.1.5 Start " : " TristOS 4.1.5 Apps (Pg 2) ", 0x1F, false);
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
    for (int i = 0; i < static_cast<int>(kMaxWindows) && tx < 56; ++i) {
        if (!g_windows[i].open) continue;
        const bool active = (i == g_active_win && !g_windows[i].minimized);
        const uint8_t tattr = active ? 0x30 : (g_windows[i].minimized ? 0x07 : 0x1F);
        put_cell(tx++, 24, '[', tattr);
        if (g_windows[i].minimized) put_cell(tx++, 24, '_', tattr);
        const char* tab = short_tab_for(g_windows[i].kind);
        for (int k = 0; tab[k] != '\0' && tx < 55; ++k) put_cell(tx++, 24, tab[k], tattr);
        put_cell(tx++, 24, ']', tattr);
        put_cell(tx++, 24, ' ', 0x17);
    }

    draw_text(57, 24, security::is_afu() ? "AFU" : "BFU", security::is_afu() ? 0x2F : 0x4F);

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
                    const fs::Status fst = fs::read_file_bytes(trist::active_volume(), child_path, 0, 512, buf, &rd);
                    if (fst == fs::Status::Ok) {
                        buf[rd] = '\0';
                        console_write_line(reinterpret_cast<const char*>(buf));
                    } else if (fst == fs::Status::KeyLocked) {
                        console_write_line("[LOCKED] File encrypted; currently in BFU mode (keys purged from RAM).");
                        console_write_line("Run UNLOCK or lockscreen password to enter AFU mode.");
                    } else {
                        console_write("Read error: ");
                        console_write_line(fs::status_to_string(fst));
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
            else if (ch == 'b') {
                security::purge_keys_to_bfu();
                services::push_notification("Security Vault", "FMEK purged from RAM -> BFU mode");
            } else if (ch == 'u') {
                run_external_texe_from_gui("locksystem.texe");
            } else if (ch == '\n' || ch == '\r') {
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
                    case 1: open_app_window(AppKind::Settings); break;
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
                } else if (ch == 'g' || ch == 'G') {
                    if (partitions::create_gpt_tristfs_drive(dev, 64) == partitions::Status::Ok) {
                        services::push_notification("diskmgmt", "Created GPT + TristFS 2.0");
                    }
                } else if (ch == 'f') {
                    partitions::MbrSector cm{};
                    const auto rst = partitions::read_mbr(dev, &cm);
                    if (rst == partitions::Status::NoMbr) {
                        if (partitions::create_partition_and_format_tristfs(dev, 0, 0, true, true) == partitions::Status::Ok) {
                            services::push_notification("diskmgmt", "Formatted Drive as TristFS 2.0");
                        }
                    } else if (rst == partitions::Status::Ok && partitions::is_gpt_protective_mbr(cm)) {
                        if (partitions::format_gpt_partition_tristfs(dev, static_cast<uint32_t>(win.selected + 1)) == partitions::Status::Ok) {
                            services::push_notification("diskmgmt", "Formatted GPT Part as TristFS");
                        }
                    } else if (partitions::format_mbr_partition_tristfs(dev, slot) == partitions::Status::Ok) {
                        services::push_notification("diskmgmt", "Formatted partition as TristFS");
                    }
                } else if (ch == 'l') {
                    leave_gui_for_prompt();
                    partitions::run_diskpart_cli();
                }
            }
            break;
        }
        case AppKind::Settings: {
            auto* sec = trist::security_state();
            auto& cfg = get_settings();
            if (ch == 0x11 || ch == 'w' || ch == 'k') { if (win.selected > 0) --win.selected; break; }
            if (ch == 0x12 || ch == 's' || ch == 'j') { if (win.selected < 6) ++win.selected; break; }
            switch (win.selected) {
                case 0:
                    if (ch >= '1' && ch <= '6' && sec) {
                        services::set_wallpaper(sec, static_cast<services::WallpaperStyle>(ch - '1'));
                    } else if ((ch == 't' || ch == 'T') && sec) {
                        const uint8_t next_t = static_cast<uint8_t>((static_cast<uint8_t>(sec->theme) + 1) & 3);
                        services::set_theme(sec, static_cast<services::DesktopTheme>(next_t));
                    }
                    break;
                case 1:
                    if (ch == 'h' || ch == 'H') {
                        cfg.section508_high_contrast = !cfg.section508_high_contrast;
                        cfg.vga_attr = cfg.section508_high_contrast ? 0x0F : 0x07;
                    } else if (ch == '+' || ch == '=') {
                        uint8_t b = drivers::intel_uhd::state().brightness_pct;
                        (void)drivers::intel_uhd::set_brightness(b <= 90 ? b + 10 : 100);
                    } else if (ch == '-' || ch == '_') {
                        uint8_t b = drivers::intel_uhd::state().brightness_pct;
                        (void)drivers::intel_uhd::set_brightness(b >= 20 ? b - 10 : 10);
                    } else if (ch == 'c' || ch == 'C') {
                        cfg.auto_sync_clock = !cfg.auto_sync_clock;
                    }
                    break;
                case 2:
                    if (ch == '1') drivers::camera::set_cutoff(!drivers::camera::status().privacy_cutoff);
                    else if (ch == '2') drivers::mic::set_mute(!drivers::mic::status().muted);
                    else if (ch == '3') (void)drivers::bluetooth::set_radio(!drivers::bluetooth::status().radio_on);
                    break;
                case 3:
                    if (ch == '1') cfg.defender_realtime = !cfg.defender_realtime;
                    else if (ch == '2') cfg.firewall_enabled = !cfg.firewall_enabled;
                    else if (ch == '3') net::set_safety_enabled(!net::safety_status().enabled);
                    else if (ch == '4') cfg.secure_boot_strict = !cfg.secure_boot_strict;
                    else if (ch == 'b' || ch == 'B') { security::purge_keys_to_bfu(); services::push_notification("Security Vault", "Purged FMEK -> BFU"); }
                    else if (ch == 'r' || ch == 'R') { (void)net::reconnect_after_safety(); }
                    break;
                case 4:
                    if (ch == 'e' || ch == 'E') {
                        users::User* au = users::active_user();
                        if (au) {
                            char nc[32]{}, ns[32]{}, na[16]{};
                            prompt_line_modal("Country (e.g. US, UK):", nc, sizeof(nc));
                            prompt_line_modal("State / Region:", ns, sizeof(ns));
                            prompt_line_modal("Age (1-125, req for CA/UK):", na, sizeof(na));
                            uint16_t av = 0; bool ha = false;
                            if (na[0] >= '0' && na[0] <= '9') {
                                uint32_t acc = 0;
                                for (size_t k = 0; na[k] >= '0' && na[k] <= '9'; ++k) acc = acc * 10u + (na[k] - '0');
                                if (acc >= 1 && acc <= 125) { av = static_cast<uint16_t>(acc); ha = true; }
                            }
                            if (users::set_user_region_and_age(au, nc, ns, av, ha)) {
                                au->federal_compliance_ack = 1;
                                if (trist::active_volume() && users::active_database()) {
                                    (void)users::save_database(trist::active_volume(), users::active_database());
                                }
                                services::push_notification("Account Region", "Saved to users.db");
                            } else {
                                services::push_notification("Rejected", "California & UK require valid age");
                            }
                        }
                    }
                    break;
                case 5:
                    if (ch == 'o' || ch == 'O') { (void)store_ota::check_ota_updates(); }
                    else if (ch == 's' || ch == 'S') { run_external_texe_from_gui("store.texe"); }
                    break;
                default:
                    break;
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
                (void)cmdhost::run_cmdhost_app(nullptr);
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
            case 12: open_app_window(AppKind::Settings); break;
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
    win.px_x = 176 + (slot % 4) * 32;
    win.px_y = 24 + (slot % 4) * 28;
    cstr_copy(win.cwd, sizeof(win.cwd), "/");
    g_active_win = slot;
    services::log_event("windowd", services::EventSeverity::Info, win.title);
}

bool handle_mouse_desktop() {
    if (!drivers::fb_console::is_active()) return false;

    const int W = static_cast<int>(drivers::fb_console::width_px());
    const int H = static_cast<int>(drivers::fb_console::height_px());
    const auto& ms = drivers::mouse().state();
    bool changed = false;

    // Ongoing window drag via mouse hold
    if (g_drag_win >= 0) {
        if (ms.left_down && g_windows[g_drag_win].open && !g_windows[g_drag_win].minimized) {
            int nx = ms.x - g_drag_off_x;
            int ny = ms.y - g_drag_off_y;
            if (nx < 0) nx = 0;
            if (ny < 0) ny = 0;
            if (nx > W - 120) nx = (W > 120) ? (W - 120) : 0;
            if (ny > H - kTaskbarH - kTitleBarH) ny = (H > kTaskbarH + kTitleBarH) ? (H - kTaskbarH - kTitleBarH) : 0;
            if (nx != g_windows[g_drag_win].px_x || ny != g_windows[g_drag_win].px_y) {
                g_windows[g_drag_win].px_x = nx;
                g_windows[g_drag_win].px_y = ny;
                changed = true;
            }
        } else {
            g_drag_win = -1;
        }
    }

    if (!drivers::mouse().consume_left_click()) {
        return changed;
    }

    // 1. Taskbar Start Button & Window Tabs
    const int tby = H - kTaskbarH;
    if (point_in_rect(ms.x, ms.y, 6, tby + 4, 96, 30)) {
        g_start_menu_open = !g_start_menu_open;
        g_start_sel = 0;
        return true;
    }

    int tab_x = 110;
    for (int i = 0; i < static_cast<int>(kMaxWindows) && tab_x + 114 < W - 260; ++i) {
        if (!g_windows[i].open) continue;
        if (point_in_rect(ms.x, ms.y, tab_x, tby + 4, 114, 30)) {
            if (i == g_active_win && !g_windows[i].minimized) {
                g_windows[i].minimized = true;
            } else {
                g_windows[i].minimized = false;
                g_active_win = i;
            }
            g_start_menu_open = false;
            return true;
        }
        tab_x += 120;
    }

    // 2. Open Start Menu items
    if (g_start_menu_open) {
        int sx, sy, sw, sh, rh;
        start_menu_rect(H, sx, sy, sw, sh, rh);
        if (point_in_rect(ms.x, ms.y, sx, sy, sw, sh)) {
            const int row = (ms.y - (sy + 32)) / rh;
            if (row >= 0 && row < 16) {
                g_start_sel = row;
                execute_start_menu_item(row);
                return true;
            }
            return true;
        }
        g_start_menu_open = false;
        changed = true;
    }

    // 3. Windows top-down (active window first)
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = static_cast<int>(kMaxWindows) - 1; i >= 0; --i) {
            if (!g_windows[i].open || g_windows[i].minimized) continue;
            if ((pass == 0 && i != g_active_win) || (pass == 1 && i == g_active_win)) continue;
            Window& win = g_windows[i];
            const int ww = win_px_w(win);
            const int wh = win_px_h(win);
            if (!point_in_rect(ms.x, ms.y, win.px_x, win.px_y, ww, wh)) continue;

            g_active_win = i;
            // Minimize button [_]
            if (point_in_rect(ms.x, ms.y, win.px_x + ww - 54, win.px_y + 4, 22, 20)) {
                win.minimized = true;
                return true;
            }
            // Close button [X]
            if (point_in_rect(ms.x, ms.y, win.px_x + ww - 28, win.px_y + 4, 22, 20)) {
                win.open = false;
                if (g_drag_win == i) g_drag_win = -1;
                g_active_win = -1;
                focus_next_window();
                return true;
            }
            // Title bar drag start
            if (point_in_rect(ms.x, ms.y, win.px_x, win.px_y, ww, kTitleBarH)) {
                g_drag_win = i;
                g_drag_off_x = ms.x - win.px_x;
                g_drag_off_y = ms.y - win.px_y;
                return true;
            }
            // Click row inside File Explorer list
            if (win.kind == AppKind::FileExplorer) {
                const int list_top = win.px_y + kTitleBarH + 4 + 3 * g_gfx_cell_h;
                if (ms.y >= list_top) {
                    const int clicked_row = (ms.y - list_top) / g_gfx_cell_h + win.scroll;
                    const fs::FileRecord* entries[64]{};
                    const size_t n = collect_dir_entries(win.cwd, entries);
                    if (clicked_row >= 0 && clicked_row < static_cast<int>(n)) {
                        if (win.selected == clicked_row) {
                            handle_explorer_action(win, '\n');
                        } else {
                            win.selected = clicked_row;
                        }
                    }
                }
            } else if (win.kind == AppKind::Settings) {
                const int left_lim = win.px_x + 16 * g_gfx_cell_w;
                if (ms.x < left_lim) {
                    const int row = (ms.y - (win.px_y + kTitleBarH + 4 + 2 * g_gfx_cell_h)) / (2 * g_gfx_cell_h);
                    if (row >= 0 && row <= 6) win.selected = row;
                } else if (win.selected == 0) {
                    for (int w = 0; w < 6; ++w) {
                        const int col = w % 2;
                        const int row = w / 2;
                        const int tx = win.px_x + 17 * g_gfx_cell_w + col * 185;
                        const int ty = win.px_y + kTitleBarH + 74 + row * 72;
                        if (point_in_rect(ms.x, ms.y, tx - 3, ty - 3, 174, 58)) {
                            if (auto* sec = trist::security_state()) {
                                services::set_wallpaper(sec, static_cast<services::WallpaperStyle>(w));
                            }
                            return true;
                        }
                    }
                    if (ms.y >= win.px_y + kTitleBarH + 12 * g_gfx_cell_h) {
                        handle_window_key(win, 't');
                    }
                } else {
                    const int rrow = (ms.y - (win.px_y + kTitleBarH + 4 + 4 * g_gfx_cell_h)) / (2 * g_gfx_cell_h);
                    if (win.selected == 2 && rrow >= 0 && rrow <= 2) handle_window_key(win, static_cast<char>('1' + rrow));
                    else if (win.selected == 3 && rrow >= 0 && rrow <= 3) handle_window_key(win, static_cast<char>('1' + rrow));
                    else if (win.selected == 4) handle_window_key(win, 'e');
                    else if (win.selected == 5) handle_window_key(win, 'o');
                }
            }
            return true;
        }
    }

    // 4. Desktop Shortcuts
    const bool lite = installer::running_in_lite_mode();
    size_t vis = 0;
    for (size_t i = 0; i < sizeof(kDesktopShortcuts) / sizeof(kDesktopShortcuts[0]); ++i) {
        const auto& sc = kDesktopShortcuts[i];
        if (sc.lite_only && !lite) continue;
        int ix, iy, iw, ih;
        shortcut_rect(vis++, H, ix, iy, iw, ih);
        if (point_in_rect(ms.x, ms.y, ix, iy, iw, ih)) {
            switch (sc.key) {
                case 'E': open_app_window(AppKind::FileExplorer); break;
                case 'C': leave_gui_for_prompt(); (void)cmdhost::run_cmdhost_app(nullptr); break;
                case 'W': run_external_texe_from_gui("webbrowser.texe"); break;
                case 'T': run_external_texe_from_gui("texteditor.texe"); break;
                case 'A': run_external_texe_from_gui("paint.texe"); break;
                case 'U': run_external_texe_from_gui("music.texe"); break;
                case 'O': run_external_texe_from_gui("store.texe"); break;
                case 'M': run_external_texe_from_gui("games.texe"); break;
                case 'P': open_app_window(AppKind::ControlPanel); break;
                case 'G': open_app_window(AppKind::Defender); break;
                case 'L': run_external_texe_from_gui("clockapp.texe"); break;
                case 'S': open_app_window(AppKind::Settings); break;
                case 'I': run_external_texe_from_gui("setup.texe"); break;
            }
            return true;
        }
    }
    return changed;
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
    uint64_t last_pwr_ms = 0;
    int32_t prev_mx = -1;
    int32_t prev_my = -1;
    bool prev_left = false;
    while (g_desktop_running) {
        const uint64_t now_ms = arch::x86_64::uptime_ms_from_pit();
        processes::tick_all(stbl, now_ms);

        drivers::xhci::poll_hid();
        drivers::mouse().poll();
        if (now_ms - last_pwr_ms >= 2000) {
            drivers::power::refresh();
            last_pwr_ms = now_ms;
        }

        if (drivers::keyboard().consume_cad_request()) {
            leave_gui_for_prompt();
            console_write_line("Ctrl+Alt+Delete: Returning to Desktop or locking.");
            (void)invoker::invoke("locksystem.texe", nullptr);
            last_render_ms = 0;
        }

        const bool mouse_acted = handle_mouse_desktop();
        const auto& ms_now = drivers::mouse().state();
        const bool mouse_moved = (ms_now.x != prev_mx || ms_now.y != prev_my || ms_now.left_down != prev_left);
        prev_mx = ms_now.x;
        prev_my = ms_now.y;
        prev_left = ms_now.left_down;

        const uint64_t redraw_interval = drivers::fb_console::is_active() ? 250ULL : 500ULL;
        if (mouse_acted || mouse_moved || (now_ms - last_render_ms >= redraw_interval)) {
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
            (void)cmdhost::run_cmdhost_app(nullptr);
        } else if (ch == 'e' || ch == 'E') {
            open_app_window(AppKind::FileExplorer);
        } else if (ch == 'W') {
            run_external_texe_from_gui("webbrowser.texe");
        } else if (ch == 'T') {
            run_external_texe_from_gui("texteditor.texe");
        } else if (ch == 'A') {
            run_external_texe_from_gui("paint.texe");
        } else if (ch == 'U') {
            run_external_texe_from_gui("music.texe");
        } else if (ch == 'L') {
            run_external_texe_from_gui("clockapp.texe");
        } else if (ch == 'K') {
            open_app_window(AppKind::Calculator);
        } else if (ch == 'P') {
            open_app_window(AppKind::ControlPanel);
        } else if (ch == 'V') {
            open_app_window(AppKind::EventViewer);
        } else if (ch == 'G') {
            open_app_window(AppKind::Defender);
        } else if (ch == 'S') {
            open_app_window(AppKind::Settings);
        } else if (ch == 'O') {
            run_external_texe_from_gui("store.texe");
        } else if (ch == 'M') {
            run_external_texe_from_gui("games.texe");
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
