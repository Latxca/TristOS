// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "kernel.hpp"
#include "api.hpp"
#include "apps41.hpp"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/idt.hpp"
#include "audio.hpp"
#include "boot_logo.hpp"
#include "certs.hpp"
#include "clock.hpp"
#include "cmdhost.hpp"
#include "crypto.hpp"
#include "devices.hpp"
#include "drivers.hpp"
#include "drivers/ata.hpp"
#include "drivers/bluetooth.hpp"
#include "drivers/camera.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mic.hpp"
#include "drivers/mouse.hpp"
#include "drivers/pci.hpp"
#include "drivers/platform_intel_dell.hpp"
#include "drivers/power.hpp"
#include "drivers/sdhci.hpp"
#include "drivers/serial.hpp"
#include "drivers/xhci.hpp"
#include "fs.hpp"
#include "fs_io.hpp"
#include "hardware.hpp"
#include "installer.hpp"
#include "invoker.hpp"
#include "media.hpp"
#include "net.hpp"
#include "panic.hpp"
#include "partitions.hpp"
#include "pcb.hpp"
#include "pmm.hpp"
#include "processes.hpp"
#include "security_vault.hpp"
#include "services.hpp"
#include "settings.hpp"
#include "shell.hpp"
#include "storage.hpp"
#include "store_ota.hpp"
#include "telephony.hpp"
#include "texe.hpp"
#include "uefi.hpp"
#include "ui.hpp"
#include "users.hpp"
#include "version.hpp"
#include "video.hpp"

extern "C" {
extern uint8_t __bss_start[];
extern uint8_t __bss_end[];
}

namespace trist {

static volatile uint16_t* const vga_text = reinterpret_cast<volatile uint16_t*>(0xb8000);
static uint32_t cursor = 0;
static uint8_t g_vga_attr = 0x07;

static hardware::SystemInfo g_system_info;
static processes::Table g_process_table_legacy;
static proc::ProcessTable g_proc_table;
static services::SecurityState g_service_state;
static telephony::State g_telephone_state;
static audio::State g_audio_state;
static certs::Store g_certificate_store;
static video::GpuState g_gpu_state;
static fs::Volume g_volume;
static users::UserDatabase g_user_db;
static users::User* g_active_user = nullptr;

// 2 MiB fallback RAMDisk when no ATA disk is present
alignas(4096) static uint8_t g_ramdisk_storage[2 * 1024 * 1024];

static void security_menu();

static void taskbar_render() {
    const char* bar = " Start | Explorer | TristCmd | Settings | Ctrl+Alt+Del: Security ";
    for (uint32_t i = 0; i < 80; ++i) {
        vga_text[24 * 80 + i] = 0x1720;
        if (drivers::fb_console::is_active()) {
            drivers::fb_console::put_cell(i, 24, ' ', 0x17);
        }
    }
    for (uint32_t i = 0; bar[i] != 0 && i < 80; ++i) {
        vga_text[24 * 80 + i] = static_cast<uint16_t>(0x1700 | static_cast<uint8_t>(bar[i]));
        if (drivers::fb_console::is_active()) {
            drivers::fb_console::put_cell(i, 24, bar[i], 0x17);
        }
    }
}

static void scroll_up_if_needed() {
    // Keep rows 0..23 for console, row 24 for taskbar
    if (cursor < 80 * 24) return;
    for (uint32_t row = 0; row < 23; ++row) {
        for (uint32_t col = 0; col < 80; ++col) {
            vga_text[row * 80 + col] = vga_text[(row + 1) * 80 + col];
        }
    }
    const uint16_t blank = static_cast<uint16_t>((static_cast<uint16_t>(g_vga_attr) << 8) | ' ');
    for (uint32_t col = 0; col < 80; ++col) {
        vga_text[23 * 80 + col] = blank;
    }
    if (drivers::fb_console::is_active()) {
        drivers::fb_console::scroll_up(24, g_vga_attr);
    }
    cursor = 23 * 80;
    taskbar_render();
}

void console_init() {
    cursor = 0;
    const uint16_t blank = static_cast<uint16_t>((static_cast<uint16_t>(g_vga_attr) << 8) | ' ');
    for (uint32_t i = 0; i < 80 * 24; ++i) {
        vga_text[i] = blank;
    }
    if (drivers::fb_console::is_active()) {
        drivers::fb_console::clear(g_vga_attr);
    }
    taskbar_render();
    clock::update_screen();
}

void console_set_color(uint8_t vga_attr) {
    g_vga_attr = vga_attr;
    for (uint32_t i = 0; i < 80 * 24; ++i) {
        const uint8_t ch = static_cast<uint8_t>(vga_text[i] & 0xFFu);
        vga_text[i] = static_cast<uint16_t>((static_cast<uint16_t>(g_vga_attr) << 8) | ch);
        if (drivers::fb_console::is_active()) {
            drivers::fb_console::put_cell(i % 80u, i / 80u, static_cast<char>(ch), g_vga_attr);
        }
    }
}

void console_write(const char* text) {
    if (!text) return;
    while (*text != 0) {
        const char c = *text++;
        drivers::serial::write_char(c);
        if (c == '\n') {
            cursor = ((cursor / 80) + 1) * 80;
            scroll_up_if_needed();
        } else if (c == '\b') {
            if (cursor > 0) {
                --cursor;
                vga_text[cursor] = static_cast<uint16_t>((static_cast<uint16_t>(g_vga_attr) << 8) | ' ');
                if (drivers::fb_console::is_active()) {
                    drivers::fb_console::put_cell(cursor % 80u, cursor / 80u, ' ', g_vga_attr);
                }
            }
        } else {
            scroll_up_if_needed();
            vga_text[cursor] = static_cast<uint16_t>((static_cast<uint16_t>(g_vga_attr) << 8) | static_cast<uint8_t>(c));
            if (drivers::fb_console::is_active()) {
                drivers::fb_console::put_cell(cursor % 80u, cursor / 80u, c, g_vga_attr);
            }
            ++cursor;
            scroll_up_if_needed();
        }
    }
}

void console_write_line(const char* text) {
    console_write(text);
    console_write("\n");
}

void console_write_hex(uint64_t value) {
    const char digits[] = "0123456789abcdef";
    char output[17];
    output[16] = 0;
    for (int i = 15; i >= 0; --i) {
        output[i] = digits[value & 0xf];
        value >>= 4;
    }
    console_write(output);
}

void console_write_dec(uint64_t value) {
    char buf[24];
    size_t n = 0;
    if (value == 0) {
        buf[n++] = '0';
    } else {
        char rev[24];
        size_t r = 0;
        while (value > 0 && r < sizeof(rev)) {
            rev[r++] = static_cast<char>('0' + (value % 10));
            value /= 10;
        }
        while (r > 0) buf[n++] = rev[--r];
    }
    buf[n] = '\0';
    console_write(buf);
}

static bool poll_any_input_char(char& out_c) {
    drivers::xhci::poll_hid();
    drivers::mouse().poll();
    if (drivers::keyboard().poll_char(out_c)) return true;
    if (drivers::serial::try_read_char(out_c)) return true;
    return false;
}

int console_read_line(char* buffer, uint32_t capacity, bool echo) {
    if (!buffer || capacity == 0) return -1;
    uint32_t length = 0;
    uint64_t last_clock_ms = 0;
    for (;;) {
        const uint64_t now_ms = arch::x86_64::uptime_ms_from_pit();
        processes::tick_all(&g_process_table_legacy, now_ms);
        if (now_ms - last_clock_ms >= 500) {
            clock::update_screen();
            taskbar_render();
            last_clock_ms = now_ms;
        }

        if (drivers::keyboard().consume_cad_request()) {
            security_menu();
            buffer[0] = '\0';
            return -1;
        }

        char key = 0;
        if (!poll_any_input_char(key)) {
            asm volatile("hlt");
            continue;
        }

        if (key == '\n' || key == '\r') {
            buffer[length] = '\0';
            console_write_line("");
            return static_cast<int>(length);
        }
        if (key == '\b' || key == 127) {
            if (length > 0) {
                --length;
                if (echo) console_write("\b \b");
            }
            continue;
        }
        if (key >= 32 && key < 127 && length + 1 < capacity) {
            buffer[length++] = key;
            if (echo) {
                char out[2] = {key, '\0'};
                console_write(out);
            } else {
                console_write("*");
            }
        }
    }
}

static void wait_any_key_impl() {
    char ch = 0;
    while (!poll_any_input_char(ch)) {
        asm volatile("hlt");
    }
}

static void power_off_impl() {
    console_write_line("Purging encryption keys from RAM, flushing FS, and powering off...");
    (void)fs::sync(&g_volume);
    security::purge_keys_to_bfu();
    drivers::power::acpi_power_off();
}

static void security_menu() {
    console_write_line("");
    console_write_line("=== Control-Alt-Delete Security Options ===");
    console_write_line("  l - lock workstation (AFU: keep FS keys in RAM for apps)");
    console_write_line("  b - lock & PURGE FS encryption keys from RAM (BFU mode)");
    console_write_line("  s - sign out and purge keys to BFU");
    console_write_line("  p - power off (purge keys + ACPI S5)");
    console_write_line("  c - cancel");
    console_write("cad> ");
    char choice[8];
    console_read_line(choice, sizeof(choice), true);
    if (choice[0] == 'l') lock_screen();
    else if (choice[0] == 'b') {
        security::purge_keys_to_bfu();
        lock_screen();
    } else if (choice[0] == 's') {
        security::purge_keys_to_bfu();
        console_write_line("Signed out; encryption keys purged -> BFU mode.");
        lock_screen();
    } else if (choice[0] == 'p') {
        power_off_impl();
    }
}

static bool same_ci_3(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = a[i], cb = b[i];
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
        ++i;
    }
    return a[i] == b[i];
}

void lock_screen() {
    console_write_line("+---------------- locksystem.texe ----------------+");
    if (security::is_afu()) {
        security::set_screen_locked(true);
    }
    console_write("Vault Mode: ");
    console_write_line(security::is_bfu()
                           ? "BFU (FS encryption keys PURGED from RAM)"
                           : "AFU (FS keys kept in RAM so apps keep working)");
    if (g_active_user == nullptr) {
        console_write_line("No active user account; session unlocked.");
        return;
    }
    for (;;) {
        console_write("Workstation locked [");
        console_write(security::mode_name());
        console_write("] for ");
        console_write_line(g_active_user->display_name);
        console_write("Password (blank=switch user, 'bfu'=purge FS keys): ");
        char pw[64]{};
        console_read_line(pw, sizeof(pw), false);
        if (same_ci_3(pw, "bfu")) {
            crypto::secure_zero(pw, sizeof(pw));
            security::purge_keys_to_bfu();
            console_write_line("FMEK purged from RAM -> now in BFU mode.");
            continue;
        }
        if (pw[0] == '\0') {
            console_write("Username: ");
            char uname[24]{};
            console_read_line(uname, sizeof(uname), true);
            users::User* found = users::find(&g_user_db, uname);
            if (!found) {
                console_write_line("Unknown user.");
                continue;
            }
            console_write("Password: ");
            console_read_line(pw, sizeof(pw), false);
            if (users::verify_password(found, pw)) {
                if (security::is_bfu()) {
                    if (!security::unlock_first(&g_volume, pw)) {
                        crypto::secure_zero(pw, sizeof(pw));
                        console_write_line("Failed to unwrap FS keybag.");
                        continue;
                    }
                }
                crypto::secure_zero(pw, sizeof(pw));
                security::set_screen_locked(false);
                g_active_user = found;
                users::set_active_user(g_active_user);
                console_write("Unlocked (AFU) - Welcome back, ");
                console_write_line(g_active_user->display_name);
                return;
            }
            crypto::secure_zero(pw, sizeof(pw));
        } else if (users::verify_password(g_active_user, pw)) {
            if (security::is_bfu()) {
                if (!security::unlock_first(&g_volume, pw)) {
                    crypto::secure_zero(pw, sizeof(pw));
                    console_write_line("Failed to unwrap FS keybag.");
                    continue;
                }
            }
            crypto::secure_zero(pw, sizeof(pw));
            security::set_screen_locked(false);
            console_write_line("Unlocked -> AFU active (FS keys in RAM).");
            return;
        }
        crypto::secure_zero(pw, sizeof(pw));
        console_write_line("Incorrect password.");
    }
}

static void change_password() {
    if (g_active_user == nullptr) {
        console_write_line("No active user.");
        return;
    }
    char old_pw[64]{}, new_pw[64]{}, confirm[64]{};
    console_write("Current password: ");
    console_read_line(old_pw, sizeof(old_pw), false);
    if (!users::verify_password(g_active_user, old_pw)) {
        crypto::secure_zero(old_pw, sizeof(old_pw));
        console_write_line("Current password incorrect.");
        return;
    }
    console_write("New password: ");
    console_read_line(new_pw, sizeof(new_pw), false);
    console_write("Confirm new password: ");
    console_read_line(confirm, sizeof(confirm), false);
    size_t i = 0;
    while (new_pw[i] != '\0' && new_pw[i] == confirm[i]) ++i;
    if (new_pw[0] == '\0' || new_pw[i] != confirm[i]) {
        crypto::secure_zero(old_pw, sizeof(old_pw));
        crypto::secure_zero(new_pw, sizeof(new_pw));
        crypto::secure_zero(confirm, sizeof(confirm));
        console_write_line("Passwords do not match or empty.");
        return;
    }
    if (users::set_password(g_active_user, new_pw)) {
        (void)security::rekey_password(&g_volume, old_pw, new_pw);
        (void)users::save_database(&g_volume, &g_user_db);
        console_write_line("Password and FS keybag updated and persisted.");
    }
    crypto::secure_zero(old_pw, sizeof(old_pw));
    crypto::secure_zero(new_pw, sizeof(new_pw));
    crypto::secure_zero(confirm, sizeof(confirm));
}

void explorer() {
    ui::run_tristexplorer_shell();
}

void command_prompt() {
    (void)cmdhost::run_cmdhost_app(nullptr);
}

static int32_t app_calculator(const invoker::InvokeArgs*) { media::calculator(); return 0; }
static int32_t app_browser(const invoker::InvokeArgs*) { media::browser(); return 0; }
static int32_t app_editor(const invoker::InvokeArgs*) { media::text_editor(); return 0; }
static int32_t app_pdf(const invoker::InvokeArgs*) { media::pdf_viewer(); return 0; }
static int32_t app_office(const invoker::InvokeArgs*) { media::office_suite(); return 0; }
static int32_t app_camera(const invoker::InvokeArgs*) { media::camera(); return 0; }
static int32_t app_photos(const invoker::InvokeArgs*) { media::photos(); return 0; }
static int32_t app_videos(const invoker::InvokeArgs*) { media::videos(); return 0; }
static int32_t app_sound(const invoker::InvokeArgs*) { audio::show_status(&g_audio_state); return 0; }
static int32_t app_telephone(const invoker::InvokeArgs*) {
    console_write_line("+---------------- telephone.texe ----------------+");
    telephony::show_status(&g_telephone_state);
    console_write("Encode text to Morse (or Enter to skip): ");
    char msg[64];
    console_read_line(msg, sizeof(msg));
    if (msg[0] != '\0') {
        char morse[256];
        (void)telephony::encode_morse(msg, morse, sizeof(morse));
        console_write("Morse: ");
        console_write_line(morse);
    }
    return 0;
}
static int32_t app_certmgr(const invoker::InvokeArgs*) { certs::certmgr_ui(&g_certificate_store); return 0; }
static int32_t app_locksystem(const invoker::InvokeArgs* args) {
    if (args != nullptr && args->argc > 1 && args->argv[1] != nullptr && same_ci_3(args->argv[1], "bfu")) {
        security::purge_keys_to_bfu();
    }
    lock_screen();
    return 0;
}
static int32_t app_settings(const invoker::InvokeArgs*) { settings_app(); return 0; }
static int32_t app_explorer(const invoker::InvokeArgs*) { ui::run_tristexplorer_shell(); return 0; }
static int32_t app_systemui(const invoker::InvokeArgs*) { ui::run_systemui(); return 0; }
static int32_t app_controlpanel(const invoker::InvokeArgs*) { ui::run_control_panel_ui(); return 0; }
static int32_t app_eventviewer(const invoker::InvokeArgs*) { ui::run_event_viewer_ui(); return 0; }
static int32_t app_backup(const invoker::InvokeArgs*) { ui::run_backup_ui(); return 0; }
static int32_t app_calendar(const invoker::InvokeArgs*) { ui::run_calendar_ui(); return 0; }
static int32_t app_contacts(const invoker::InvokeArgs*) { ui::run_contacts_ui(); return 0; }
static int32_t app_taskmgr(const invoker::InvokeArgs*) { ui::run_taskmgr_ui(); return 0; }
static int32_t app_diskmgmt(const invoker::InvokeArgs*) { ui::run_diskmgmt_ui(); return 0; }
static int32_t app_diskpart(const invoker::InvokeArgs*) { partitions::run_diskpart_cli(); return 0; }
static int32_t app_setup(const invoker::InvokeArgs*) { installer::run_setup_wizard(); return 0; }
static int32_t app_paint(const invoker::InvokeArgs*) { apps41::run_paint_app(); return 0; }
static int32_t app_devmgr(const invoker::InvokeArgs*) { apps41::run_devmgr_app(); return 0; }
static int32_t app_music(const invoker::InvokeArgs*) { apps41::run_music_app(); return 0; }
static int32_t app_hexedit(const invoker::InvokeArgs*) { apps41::run_hexedit_app(); return 0; }
static int32_t app_nettools(const invoker::InvokeArgs*) { apps41::run_nettools_app(); return 0; }
static int32_t app_hashutil(const invoker::InvokeArgs*) { apps41::run_hashutil_app(); return 0; }
static int32_t app_clockapp(const invoker::InvokeArgs*) { apps41::run_clock_app(); return 0; }
static int32_t app_games(const invoker::InvokeArgs*) { apps41::run_games_app(); return 0; }
static int32_t app_store(const invoker::InvokeArgs*) { store_ota::run_store_app(); return 0; }
static int32_t app_ota(const invoker::InvokeArgs*) { store_ota::run_ota_app(); return 0; }
static int32_t app_defender(const invoker::InvokeArgs*) {
    services::defender_scan(&g_service_state);
    uint32_t verified = 0, failed = 0;
    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        if (g_volume.records[i].in_use) {
            if (fs::verify_signature(&g_volume, &g_volume.records[i])) ++verified;
            else ++failed;
        }
    }
    console_write("Volume T: integrity check: ");
    console_write_dec(verified);
    console_write(" verified, ");
    console_write_dec(failed);
    console_write_line(" failed.");
    return failed == 0 ? 0 : 1;
}

static bool invoke_texe(const char* name, uint32_t argc, const char* const* argv, int32_t* exit_code) {
    invoker::InvokeArgs args{};
    args.argc = argc > invoker::kMaxArgCount ? invoker::kMaxArgCount : argc;
    for (uint32_t i = 0; i < args.argc; ++i) args.argv[i] = argv == nullptr ? nullptr : argv[i];
    const invoker::InvokeResult result = invoker::invoke(name, &args);
    if (exit_code != nullptr) *exit_code = result.exit_code;
    return result.handled && result.status == invoker::Status::Ok;
}

static void setup_application_ui() {
    invoker::init_with_volume(&g_volume);
    invoker::register_texe("calculator.texe", app_calculator);
    invoker::register_texe("webbrowser.texe", app_browser);
    invoker::register_texe("texteditor.texe", app_editor);
    invoker::register_texe("pdfviewer.texe", app_pdf);
    invoker::register_texe("office.texe", app_office);
    invoker::register_texe("camera.texe", app_camera);
    invoker::register_texe("photos.texe", app_photos);
    invoker::register_texe("videos.texe", app_videos);
    invoker::register_texe("sound.texe", app_sound);
    invoker::register_texe("telephone.texe", app_telephone);
    invoker::register_texe("certmgr.texe", app_certmgr);
    invoker::register_texe("locksystem.texe", app_locksystem);
    invoker::register_texe("settings.texe", app_settings);
    invoker::register_texe("tristexplorer.texe", app_explorer);
    invoker::register_texe("systemui.texe", app_systemui);
    invoker::register_texe("controlpanel.texe", app_controlpanel);
    invoker::register_texe("eventviewer.texe", app_eventviewer);
    invoker::register_texe("backup.texe", app_backup);
    invoker::register_texe("calendar.texe", app_calendar);
    invoker::register_texe("contacts.texe", app_contacts);
    invoker::register_texe("taskmgr.texe", app_taskmgr);
    invoker::register_texe("diskmgmt.texe", app_diskmgmt);
    invoker::register_texe("diskpart.texe", app_diskpart);
    invoker::register_texe("setup.texe", app_setup);
    invoker::register_texe("defender.texe", app_defender);
    invoker::register_texe("paint.texe", app_paint);
    invoker::register_texe("devmgr.texe", app_devmgr);
    invoker::register_texe("music.texe", app_music);
    invoker::register_texe("hexedit.texe", app_hexedit);
    invoker::register_texe("nettools.texe", app_nettools);
    invoker::register_texe("hashutil.texe", app_hashutil);
    invoker::register_texe("clockapp.texe", app_clockapp);
    invoker::register_texe("games.texe", app_games);
    invoker::register_texe("store.texe", app_store);
    invoker::register_texe("otaupdate.texe", app_ota);
    invoker::register_texe("notepad.exe", app_editor);
    invoker::register_texe("cmdhost.texe", cmdhost::run_cmdhost_app);
    invoker::register_texe("tristcmd.texe", cmdhost::run_tristcmd_app);
    // Replace legacy/other shells with tristcmd.texe upheld by cmdhost.texe
    invoker::register_texe("cmd.exe", cmdhost::run_cmdhost_app);
    invoker::register_texe("powershell.exe", cmdhost::run_cmdhost_app);
    invoker::register_texe("pwsh.exe", cmdhost::run_cmdhost_app);
    invoker::register_texe("conhost.exe", cmdhost::run_cmdhost_app);
    invoker::register_texe("bash", cmdhost::run_cmdhost_app);
    invoker::register_texe("sh", cmdhost::run_cmdhost_app);

    shell::CommandContext context{};
    context.volume = &g_volume;
    context.active_username = g_active_user ? g_active_user->name : "Administrator";
    context.hostname = get_settings().hostname;
    context.write = console_write;
    context.write_line = console_write_line;
    context.read_line = console_read_line;
    context.clear_screen = console_init;
    context.set_color = console_set_color;
    context.wait_any_key = wait_any_key_impl;
    context.tick = []() { clock::update_screen(); taskbar_render(); net::poll(); };
    context.power_off = power_off_impl;
    context.invoke_texe = invoke_texe;
    context.on_explorer = explorer;
    context.on_settings = settings_app;
    context.on_password = change_password;
    context.on_taskmgr = []() {
        hardware::task_manager(&g_system_info);
        console_write_line("Kernel PCB slots:");
        for (uint32_t pid = 1; pid <= proc::kMaxProcesses; ++pid) {
            const proc::Pcb* pcb = g_proc_table.find(pid);
            if (pcb != nullptr) {
                console_write("  PID "); console_write_dec(pcb->pid);
                console_write("  "); console_write(pcb->name);
                console_write("  CR3=0x"); console_write_hex(pcb->addr_space.cr3_phys);
                console_write_line("");
            }
        }
        processes::show_background(&g_process_table_legacy);
    };
    context.on_defender = []() { (void)app_defender(nullptr); };
    context.on_firewall = []() { services::firewall_status(&g_service_state); };
    context.on_version = []() { console_write_line(version::full_string()); };
    context.on_license = []() { console_write_line(version::license_text()); };
    shell::init(context);
}

fs::Volume* active_volume() { return &g_volume; }
proc::ProcessTable* process_table() { return &g_proc_table; }
processes::Table* service_table() { return &g_process_table_legacy; }
services::SecurityState* security_state() { return &g_service_state; }
const hardware::SystemInfo* system_info() { return &g_system_info; }

extern "C" void _start(uint64_t boot_info_ptr) __attribute__((section(".text._start"), noreturn));
extern "C" void _start(uint64_t boot_info_ptr) {
    // 1. Zero kernel .bss before touching any static global
    for (uint8_t* p = __bss_start; p < __bss_end; ++p) {
        *p = 0;
    }

    // 2. Early serial + boot logo splash (OEM ACPI BGRT or tristosbootimg fallback)
    (void)drivers::serial::init();
    settings_init();
    drivers::fb_console::init(boot_info_ptr);
    bootlogo::init_and_show(boot_info_ptr);
    bootlogo::advance_spinner("Initializing memory & interrupts...");

    // 3. Physical memory manager, VM, GDT/TSS, IDT/PIC/PIT, PS/2 Keyboard
    pmm::init(boot_info_ptr);
    installer::capture_boot_images(boot_info_ptr);
    arch::x86_64::init_gdt_and_tss(0x90000);
    arch::x86_64::init_interrupts();
    drivers::keyboard().init();
    g_proc_table.init();
    api::init();

    // 4. Hardware & Storage discovery (PCI + ATA PIO + eMMC/SDHCI + xHCI USB 3.1)
    bootlogo::advance_spinner("Scanning PCI, eMMC, USB 3.1 & drives...");
    drivers::pci::scan();
    (void)storage::init();
    const size_t ata_count = drivers::ata::probe_and_register();
    const size_t sdhci_count = drivers::sdhci::probe_and_register();
    (void)drivers::xhci::probe_and_init();
    drivers::mouse().init(
        drivers::fb_console::is_active() ? static_cast<int32_t>(drivers::fb_console::width_px()) : 1366,
        drivers::fb_console::is_active() ? static_cast<int32_t>(drivers::fb_console::height_px()) : 768);

    // 5. Network (e1000 Ethernet or RTL8822BE Wi-Fi 5 + Network Safety)
    bootlogo::advance_spinner("Initializing network & safety...");
    const bool nic_ok = net::probe_and_init_nic();

    // 6. Subsystem initialization & laptop compatibility profile
    bootlogo::advance_spinner("Starting TristOS 4.1.5 services...");
    hardware::detect(&g_system_info, boot_info_ptr);
    drivers::hp_stream::probe();
    drivers::platform_intel_dell::probe();
    drivers::power::init(boot_info_ptr);
    processes::initialize(&g_process_table_legacy);
    services::initialize(&g_service_state);
    audio::initialize(&g_audio_state);
    video::initialize(&g_gpu_state);
    (void)drivers::camera::probe_and_init();
    (void)drivers::mic::probe_and_init();
    (void)drivers::bluetooth::probe_and_init();
    certs::initialize(&g_certificate_store);
    telephony::initialize(&g_telephone_state);

    static devices::DeviceState devices;
    devices::initialize(&devices);

    static drivers::DriverTable driver_table;
    drivers::initialize(&driver_table);

    bootlogo::advance_spinner("Ready.");

    console_init();
    clock::initialize();
    console_write("TristOS ");
    console_write_line(version::kVersion);
    console_write_line(version::kCopyright);

    if (boot_info_ptr != 0) {
        const auto* magic_ptr = reinterpret_cast<const uint32_t*>(boot_info_ptr);
        if (*magic_ptr == 0x54525354u) {
            console_write_line("Boot mode: UEFI (BootInfo handoff verified)");
        }
    } else {
        console_write_line("Boot mode: BIOS x64");
    }
    console_write("Boot logo: ");
    console_write_line(bootlogo::status().oem_bgrt_present
                           ? "Motherboard OEM logo (ACPI BGRT)"
                           : "tristosbootimg (no OEM BGRT present)");

    hardware::show(&g_system_info);
    drivers::hp_stream::show_summary();
    drivers::platform_intel_dell::show_summary();
    drivers::power::show_status();
    drivers::xhci::show_ports();
    drivers::camera::show_status();
    drivers::mic::show_status();
    drivers::bluetooth::show_status();
    drivers::show(&driver_table);

    console_write("Disks detected: ATA=");
    console_write_dec(ata_count);
    console_write("  eMMC/SDHCI=");
    console_write_dec(sdhci_count);
    console_write_line("");
    net::show_status();

    if (nic_ok && net::config().link_up) {
        uint64_t unix_ts = 0;
        if (net::sntp_query_unix_time({{216, 239, 35, 0}}, &unix_ts, 800)) {
            clock::set_from_unix_timestamp(unix_ts);
            console_write_line("SNTP: system clock synchronized.");
        }
    }

    // 7. Lite Mode (Live USB/DVD Installer & Updater) vs Installed Internal Drive Boot
    const bool lite_mode = installer::is_lite_mode_boot();
    users::initialize(&g_user_db);
    users::set_active_database(&g_user_db);

    if (lite_mode) {
        (void)installer::run_lite_mode_wizard();

        // User chose "Try TristOS in Lite Mode": mount isolated RAMDisk T: without touching HDD/SSD
        storage::BlockDevice* ram_dev = nullptr;
        storage::RamDiskConfig rd_cfg{};
        rd_cfg.name = "ramdisk0";
        rd_cfg.buffer = g_ramdisk_storage;
        rd_cfg.buffer_size = sizeof(g_ramdisk_storage);
        rd_cfg.block_size = storage::kDefaultSectorSize;
        rd_cfg.flags = storage::DeviceFlags::None;
        (void)storage::create_ram_disk(rd_cfg, &ram_dev);

        (void)fs::format(&g_volume, ram_dev, 0);
        installer::populate_system_tree(&g_volume);
        fsio::bind_volume(&g_volume);
        console_write_line("Lite Mode: RAMDisk T: mounted (internal drives untouched).");

        users::create(&g_user_db, "liveuser", "Lite Mode User", true);
        g_active_user = users::find(&g_user_db, "liveuser");
        users::set_password(g_active_user, "tristos");
        if (g_active_user != nullptr) {
            g_active_user->federal_compliance_ack = 1;
            (void)users::set_user_region_and_age(g_active_user, "United States", "Unspecified", 0, false);
        }
        users::set_active_user(g_active_user);
        g_user_db.oobe_complete = 1;
        security::init_bfu(&g_volume);
        (void)security::provision_keybag(&g_volume, "tristos");
        console_write_line("Security Vault: Lite Mode AFU active (run 'LOCK bfu' to test BFU purge).");
    } else {
        // Installed mode: locate and mount the internal HDD/SSD containing TristOS
        storage::BlockDevice* boot_vol_dev = nullptr;
        installer::DriveProbe probes[installer::kMaxInstallTargets]{};
        const size_t n_drives = installer::scan_internal_drives(probes);
        for (size_t i = 0; i < n_drives; ++i) {
            if (probes[i].has_tristos) {
                boot_vol_dev = probes[i].device;
                break;
            }
        }
        if (boot_vol_dev == nullptr) {
            boot_vol_dev = drivers::sdhci::primary_emmc();
        }
        if (boot_vol_dev == nullptr) {
            boot_vol_dev = drivers::ata::primary_disk();
        }
        if (boot_vol_dev == nullptr) {
            storage::RamDiskConfig rd_cfg{};
            rd_cfg.name = "ramdisk0";
            rd_cfg.buffer = g_ramdisk_storage;
            rd_cfg.buffer_size = sizeof(g_ramdisk_storage);
            rd_cfg.block_size = storage::kDefaultSectorSize;
            rd_cfg.flags = storage::DeviceFlags::None;
            (void)storage::create_ram_disk(rd_cfg, &boot_vol_dev);
        }

        if (fs::mount(&g_volume, boot_vol_dev) != fs::Status::Ok) {
            (void)fs::format(&g_volume, boot_vol_dev, 0);
            installer::populate_system_tree(&g_volume);
            console_write_line("T: TristFS formatted and initialized.");
        } else {
            console_write_line("T: TristFS mounted from internal drive.");
            if (fs::find_path(&g_volume, "/Programs/sysprobe.texe") == nullptr) {
                installer::write_ring3_sysprobe(&g_volume);
                (void)fs::sync(&g_volume);
            }
        }
        fsio::bind_volume(&g_volume);
        // Boot / restart always begins in BFU with FS keys purged from RAM
        security::init_bfu(&g_volume);

        const fs::FileRecord* signed_system = fs::find_path(&g_volume, "/TristOS/System504/locksystem.texe");
        if (signed_system != nullptr && fs::verify_signature(&g_volume, signed_system)) {
            console_write_line("securityd: system signature verified");
        } else {
            console_write_line("securityd: system signature warning");
        }

        if (!users::load_database(&g_volume, &g_user_db)) {
            char oobe_pw[64]{};
            users::run_oobe(&g_user_db, oobe_pw, sizeof(oobe_pw));
            (void)users::save_database(&g_volume, &g_user_db);
            (void)security::provision_keybag(&g_volume, oobe_pw);
            crypto::secure_zero(oobe_pw, sizeof(oobe_pw));
            for (uint32_t i = 1; i < users::kMaxUsers; ++i) {
                if (g_user_db.accounts[i].enabled && !g_user_db.accounts[i].hidden) {
                    g_active_user = &g_user_db.accounts[i];
                    users::set_active_user(g_active_user);
                    break;
                }
            }
        } else {
            for (uint32_t i = 1; i < users::kMaxUsers; ++i) {
                if (g_user_db.accounts[i].enabled && !g_user_db.accounts[i].hidden) {
                    g_active_user = &g_user_db.accounts[i];
                    users::set_active_user(g_active_user);
                    break;
                }
            }
            console_write_line("");
            console_write_line("============================================================");
            console_write_line("  TristOS Security: BEFORE FIRST UNLOCK (BFU MODE)");
            console_write_line("  Filesystem encryption keys are PURGED from RAM.");
            console_write_line("  Apps & encrypted user files stay sealed until First Unlock.");
            console_write_line("============================================================");
            for (;;) {
                console_write("First Unlock [");
                console_write(g_active_user ? g_active_user->display_name : "user");
                console_write("] password (or type 'bfu' for restricted shell): ");
                char pw[64]{};
                console_read_line(pw, sizeof(pw), false);
                if (same_ci_3(pw, "bfu")) {
                    crypto::secure_zero(pw, sizeof(pw));
                    console_write_line("Staying in BFU mode (keys purged). Encrypted files are KeyLocked.");
                    break;
                }
                if (g_active_user != nullptr && users::verify_password(g_active_user, pw)) {
                    if (security::unlock_first(&g_volume, pw)) {
                        crypto::secure_zero(pw, sizeof(pw));
                        console_write_line("First Unlock accepted -> AFU mode active (FS keys in RAM).");
                        break;
                    }
                }
                crypto::secure_zero(pw, sizeof(pw));
                console_write_line("Unlock failed. Incorrect password.");
            }
        }
    }

    const fs::FileRecord* users_dir = fs::find(&g_volume, "Users");
    if (users_dir != nullptr && g_active_user != nullptr) {
        if (fs::find_child(&g_volume, users_dir->inode, g_active_user->name) == nullptr) {
            fs::create_owned(&g_volume, users_dir->inode, g_active_user->name, 0, true, false, 1, users::kGroupAdmins);
            const fs::FileRecord* home = fs::find_child(&g_volume, users_dir->inode, g_active_user->name);
            if (home != nullptr) {
                fs::create_directory(&g_volume, home->inode, "Desktop", 1, users::kGroupAdmins);
                fs::create_directory(&g_volume, home->inode, "Documents", 1, users::kGroupAdmins);
                fs::create_directory(&g_volume, home->inode, "Downloads", 1, users::kGroupAdmins);
                fs::create_directory(&g_volume, home->inode, "Music", 1, users::kGroupAdmins);
                fs::create_directory(&g_volume, home->inode, "Pictures", 1, users::kGroupAdmins);
                fs::create_directory(&g_volume, home->inode, "Videos", 1, users::kGroupAdmins);
                fs::create_app_data(&g_volume, home->inode, "tristexplorer.texe", 1, users::kGroupAdmins);
                fs::create_app_data(&g_volume, home->inode, "settings.texe", 1, users::kGroupAdmins);
                fs::create_app_data(&g_volume, home->inode, "webbrowser.texe", 1, users::kGroupAdmins);
            }
            (void)fs::sync(&g_volume);
        }
    }

    setup_application_ui();
    cmdhost::init();
    store_ota::init();
    if (security::is_afu()) {
        services::log_event("tristexplorer", services::EventSeverity::Info, "Launching Desktop Shell & Window Manager (AFU)");
        ui::run_tristexplorer_shell();
        console_write_line("Returned to tristcmd.texe (upheld by cmdhost.texe). Type DESKTOP or EXPLORER to reopen UI, or HELP for commands.");
    } else {
        console_write_line("Restricted BFU shell active (FS keys purged). Run UNLOCK or SECURITY unlock to enter AFU.");
    }
    (void)cmdhost::run_cmdhost_app(nullptr);

    for (;;) {
        clock::update_screen();
        asm volatile("hlt");
    }
}

} // namespace trist
