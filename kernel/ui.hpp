// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::ui {

enum class AppKind : uint8_t {
    FileExplorer = 0,
    TaskManager,
    EventViewer,
    Defender,
    ControlPanel,
    Calendar,
    Contacts,
    Backup,
    Calculator,
    SystemUi,
    DiskManager,
    Settings
};

// Launches tristexplorer.texe as the unified Desktop Shell, Taskbar,
// Window Manager, and interactive File Explorer.
void run_tristexplorer_shell();

// Opens a specific system app UI directly inside the Window Manager or standalone
void open_app_window(AppKind kind);

// Standalone UI entry points for registered .texe apps
void run_control_panel_ui();
void run_event_viewer_ui();
void run_backup_ui();
void run_calendar_ui();
void run_contacts_ui();
void run_defender_ui();
void run_taskmgr_ui();
void run_systemui();
void run_diskmgmt_ui();

} // namespace trist::ui
