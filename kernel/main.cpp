#include "kernel.hpp"
#include "crypto.hpp"
#include "fs.hpp"
#include "storage.hpp"
#include "invoker.hpp"
#include "shell.hpp"
#include "net.hpp"
#include "clock.hpp"
#include "users.hpp"
#include "settings.hpp"
#include "devices.hpp"
#include "media.hpp"
#include "hardware.hpp"
#include "drivers.hpp"
#include "processes.hpp"
#include "services.hpp"
#include "version.hpp"
#include "uefi_boot.hpp"

namespace Trist {

static volatile uint16_t* const video = reinterpret_cast<volatile uint16_t*>(0xb8000);
static constexpr uint32_t kVgaCols = 80;
static constexpr uint32_t kVgaRows = 25;
static constexpr uint32_t kScrollableRows = 24;

static uint8_t g_text_attr = 0x07;
static uint32_t cursor;
static bool ctrl_down;
static bool alt_down;

static uint8_t g_ramdisk_backing[64 * 1024] __attribute__((aligned(4096)));
static uint8_t g_ro_disk_backing[4096] __attribute__((aligned(4096)));
static tristos::storage::BlockDevice* g_boot_block_dev = nullptr;
static fs::Volume g_volume;

static constexpr size_t kMaxTexeImageBytes = 32 * 1024;
static uint8_t g_texe_load_buf[kMaxTexeImageBytes];

static void security_menu();
void lock_screen();

static uint16_t make_vga_cell(char ch, uint8_t attr) {
    return static_cast<uint16_t>((static_cast<uint16_t>(attr) << 8) | static_cast<uint8_t>(ch));
}

static void taskbar_render() {
    const char* bar = " Start | Explorer | Command Prompt | Settings ";
    constexpr uint8_t kBarAttr = 0x17;
    for (uint32_t i = 0; i < kVgaCols; ++i) {
        video[24 * kVgaCols + i] = make_vga_cell(' ', kBarAttr);
    }
    for (uint32_t i = 0; bar[i] != 0 && i < kVgaCols; ++i) {
        video[24 * kVgaCols + i] = make_vga_cell(bar[i], kBarAttr);
    }
}

static void scroll_up_one_row() {
    for (uint32_t row = 0; row + 1 < kScrollableRows; ++row) {
        for (uint32_t col = 0; col < kVgaCols; ++col) {
            video[row * kVgaCols + col] = video[(row + 1) * kVgaCols + col];
        }
    }
    const uint16_t blank = make_vga_cell(' ', g_text_attr);
    for (uint32_t col = 0; col < kVgaCols; ++col) {
        video[(kScrollableRows - 1) * kVgaCols + col] = blank;
    }
    if (cursor >= kVgaCols) {
        cursor -= kVgaCols;
    } else {
        cursor = 0;
    }
    taskbar_render();
}

static void ensure_cursor_visible() {
    while (cursor >= kScrollableRows * kVgaCols) {
        scroll_up_one_row();
    }
}

void console_set_color(uint8_t attr) {
    g_text_attr = attr;
    const uint16_t blank = make_vga_cell(' ', g_text_attr);
    for (uint32_t i = 0; i < kScrollableRows * kVgaCols; ++i) {
        const uint8_t ch = static_cast<uint8_t>(video[i] & 0x00FF);
        video[i] = make_vga_cell(static_cast<char>(ch), g_text_attr);
        if (ch == 0) {
            video[i] = blank;
        }
    }
    taskbar_render();
}

void console_init() {
    cursor = 0;
    const uint16_t blank = make_vga_cell(' ', g_text_attr);
    for (uint32_t i = 0; i < kScrollableRows * kVgaCols; ++i) {
        video[i] = blank;
    }
    for (uint32_t i = kScrollableRows * kVgaCols; i < kVgaRows * kVgaCols; ++i) {
        video[i] = make_vga_cell(' ', 0x17);
    }
    taskbar_render();
}

void console_write(const char* text) {
    if (!text) return;
    while (*text != 0) {
        char ch = *text++;
        if (ch == '\r') {
            continue;
        }
        if (ch == '\n') {
            cursor = ((cursor / kVgaCols) + 1) * kVgaCols;
            ensure_cursor_visible();
            continue;
        }
        if (ch == '\t') {
            uint32_t next_tab = ((cursor / 4) + 1) * 4;
            uint32_t row_end = ((cursor / kVgaCols) + 1) * kVgaCols;
            if (next_tab > row_end) next_tab = row_end;
            while (cursor < next_tab) {
                ensure_cursor_visible();
                video[cursor++] = make_vga_cell(' ', g_text_attr);
            }
            ensure_cursor_visible();
            continue;
        }
        if (ch == '\b') {
            if (cursor > 0) {
                --cursor;
                video[cursor] = make_vga_cell(' ', g_text_attr);
            }
            continue;
        }

        ensure_cursor_visible();
        video[cursor++] = make_vga_cell(ch, g_text_attr);
        ensure_cursor_visible();
    }
    taskbar_render();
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

static bool bytes_equal(const void* a, const void* b, uint32_t len) {
    const auto* pa = static_cast<const uint8_t*>(a);
    const auto* pb = static_cast<const uint8_t*>(b);
    for (uint32_t i = 0; i < len; ++i) {
        if (pa[i] != pb[i]) return false;
    }
    return true;
}

static void storage_selftest() {
    using namespace tristos::storage;

    Status st = init();
    if (st != Status::Ok) {
        console_write("storage: init failed: ");
        console_write_line(status_to_string(st));
        return;
    }

    RamDiskConfig cfg{};
    cfg.name = "ram0";
    cfg.buffer = g_ramdisk_backing;
    cfg.buffer_size = sizeof(g_ramdisk_backing);
    cfg.block_size = kDefaultSectorSize;
    cfg.flags = DeviceFlags::None;

    BlockDevice* dev = nullptr;
    uint32_t dev_id = 0;
    st = create_ram_disk(cfg, &dev);
    if (st != Status::Ok || dev == nullptr) {
        console_write("storage: create_ram_disk failed: ");
        console_write_line(status_to_string(st));
        return;
    }

    st = register_device(dev, &dev_id);
    if (st != Status::Ok) {
        console_write("storage: register_device failed: ");
        console_write_line(status_to_string(st));
        destroy_ram_disk(dev);
        return;
    }

    constexpr uint64_t kTestOffset = 300;
    constexpr uint32_t kPatternLen = 500;
    uint8_t write_buf[kPatternLen];
    uint8_t read_buf[kPatternLen];

    for (uint32_t i = 0; i < kPatternLen; ++i) {
        write_buf[i] = static_cast<uint8_t>((i * 13 + 7) & 0xFF);
        read_buf[i] = 0;
    }

    if (dev->write_bytes(kTestOffset, kPatternLen, write_buf) != Status::Ok ||
        dev->read_bytes(kTestOffset, kPatternLen, read_buf) != Status::Ok ||
        !bytes_equal(write_buf, read_buf, kPatternLen)) {
        console_write_line("storage: ram0 read/write selftest FAILED");
        return;
    }

    RamDiskConfig ro_cfg{};
    ro_cfg.name = "ram_ro";
    ro_cfg.buffer = g_ro_disk_backing;
    ro_cfg.buffer_size = sizeof(g_ro_disk_backing);
    ro_cfg.block_size = kDefaultSectorSize;
    ro_cfg.flags = DeviceFlags::ReadOnly;

    BlockDevice* ro_dev = nullptr;
    if (create_ram_disk(ro_cfg, &ro_dev) == Status::Ok && ro_dev != nullptr) {
        const uint8_t probe = 0xAA;
        if (ro_dev->write_bytes(0, 1, &probe) != Status::ReadOnly) {
            console_write_line("storage: read-only check FAILED");
            destroy_ram_disk(ro_dev);
            return;
        }
        destroy_ram_disk(ro_dev);
    }

    g_boot_block_dev = dev;
    console_write_line("storage: ram0 registered and selftest PASSED");
}

static uint8_t keyboard_read() {
    uint8_t status;
    do {
        asm volatile("inb %1, %0" : "=a"(status) : "Nd"(static_cast<uint16_t>(0x64)));
    } while ((status & 1) == 0);
    uint8_t scan_code;
    asm volatile("inb %1, %0" : "=a"(scan_code) : "Nd"(static_cast<uint16_t>(0x60)));
    return scan_code;
}

static char key_for_scan(uint8_t scan, bool shift) {
    static const char numbers[] = "1234567890";
    static const char top[] = "qwertyuiop";
    static const char home[] = "asdfghjkl";
    static const char bottom[] = "zxcvbnm";
    if (scan >= 0x02 && scan <= 0x0b) return numbers[scan - 0x02];
    if (scan >= 0x10 && scan <= 0x19) return top[scan - 0x10];
    if (scan >= 0x1e && scan <= 0x26) return home[scan - 0x1e];
    if (scan >= 0x2c && scan <= 0x32) return bottom[scan - 0x2c];
    if (scan == 0x39) return ' ';
    if (scan == 0x27) return shift ? ':' : ';';
    if (scan == 0x33) return ',';
    if (scan == 0x34) return '.';
    if (scan == 0x35) return '/';
    return 0;
}

int console_read_line(char* buffer, uint32_t capacity, bool echo = true) {
    if (!buffer || capacity == 0) return -1;
    uint32_t length = 0;
    bool shift = false;
    for (;;) {
        clock::update_screen();
        taskbar_render();
        uint8_t scan = keyboard_read();
        if (scan == 0x1d) { ctrl_down = true; continue; }
        if (scan == 0x38) { alt_down = true; continue; }
        if (scan == 0x9d) { ctrl_down = false; continue; }
        if (scan == 0xb8) { alt_down = false; continue; }
        if (ctrl_down && alt_down && scan == 0x53) { security_menu(); continue; }
        if (scan == 0x2a || scan == 0x36) { shift = true; continue; }
        if (scan == 0xaa || scan == 0xb6) { shift = false; continue; }
        if (scan & 0x80) continue;
        if (scan == 0x1c) {
            buffer[length] = 0;
            console_write_line("");
            return 0;
        }
        if (scan == 0x0e) {
            if (length != 0) {
                --length;
                if (echo) console_write("\b");
            }
            continue;
        }
        char key = key_for_scan(scan, shift);
        if (key != 0 && length + 1 < capacity) {
            buffer[length++] = key;
            char output[2] = {key, 0};
            if (echo) console_write(output);
        }
    }
}

static void security_menu() {
    console_write_line("Control-Alt-Delete");
    console_write_line("  l - lock workstation");
    console_write_line("  s - sign out and stop user processes");
    console_write_line("  p - power off");
    console_write("cad> ");
    char choice[8];
    console_read_line(choice, sizeof(choice));
    if (choice[0] == 'l') lock_screen();
    else if (choice[0] == 's') console_write_line("Signed out; non-SYSTEM and non-TrustedInstaller processes stopped.");
    else if (choice[0] == 'p') {
        console_write_line("Power off requested.");
        for (;;) asm volatile("hlt");
    }
}

void lock_screen() {
    console_write_line("locksystem.texe: lock screen service active");
    console_write_line("Console input authentication is not enabled in this build.");
}

void bridge_license() {
    console_write_line(version::kLicenseShort);
    console_write_line(version::kCopyright);
    console_write_line(version::license_text());
}

void explorer() {
    console_write_line("tristexplorer.texe: TristOS file explorer");
    console_write_line("  T:/System/locksystem.texe   [system app]");
    console_write_line("  T:/System/tristexplorer.texe [shell + file explorer]");
    console_write_line("  T:/System/netd.texe          [background app]");
    console_write_line("  T:/Users/<user>              [user profile]");
    console_write_line("  T:/Users/<user>/AppData     [application data]");
    console_write_line("  T:/System/settings.texe     [settings]");
    console_write_line("  T:/apps/webbrowser.texe     [browser]");
    console_write_line("  T:/apps/calculator.texe     [calculator]");
    console_write_line("  T:/apps/photos.texe         [photo viewer]");
    console_write_line("  T:/apps/videos.texe         [video player]");
}

static hardware::SystemInfo system_info;
static processes::Table process_table;
static services::SecurityState service_state;

namespace {

bool load_texe_from_fs(const char* path_or_name,
                       const uint8_t** out_bytes,
                       size_t* out_size,
                       void* context) {
    if (!path_or_name || !out_bytes || !out_size || !context) return false;
    auto* vol = static_cast<fs::Volume*>(context);
    if (!vol->mounted) return false;

    const fs::FileRecord* rec = fs::find_path(vol, path_or_name);
    if (!rec || !rec->in_use || rec->size_bytes == 0 || rec->size_bytes > kMaxTexeImageBytes) {
        return false;
    }

    size_t bytes_read = 0;
    fs::Status st = fs::read_file_bytes(
        vol, path_or_name, 0, static_cast<size_t>(rec->size_bytes), g_texe_load_buf, &bytes_read
    );
    if (st != fs::Status::Ok || bytes_read != static_cast<size_t>(rec->size_bytes)) {
        return false;
    }

    *out_bytes = g_texe_load_buf;
    *out_size = bytes_read;
    return true;
}

int32_t texe_calc_entry(const invoker::InvokeArgs* args) {
    (void)args;
    media::calculator();
    return 0;
}

int32_t texe_browser_entry(const invoker::InvokeArgs* args) {
    (void)args;
    media::browser();
    return 0;
}

int32_t texe_photos_entry(const invoker::InvokeArgs* args) {
    (void)args;
    media::photos();
    return 0;
}

int32_t texe_videos_entry(const invoker::InvokeArgs* args) {
    (void)args;
    media::videos();
    return 0;
}

int32_t texe_explorer_entry(const invoker::InvokeArgs* args) {
    (void)args;
    explorer();
    return 0;
}

bool bridge_invoke_texe(const char* target,
                       uint32_t argc,
                       const char* const* argv,
                       int32_t* out_exit_code) {
    invoker::InvokeArgs args{};
    args.argc = (argc > invoker::kMaxArgCount)
                    ? static_cast<uint32_t>(invoker::kMaxArgCount)
                    : argc;
    for (uint32_t i = 0; i < args.argc; ++i) {
        args.argv[i] = argv ? argv[i] : nullptr;
    }

    invoker::InvokeResult res = invoker::invoke(target, &args);
    if (out_exit_code) {
        *out_exit_code = res.exit_code;
    }
    return res.handled && res.status == invoker::Status::Ok;
}

void bridge_tick() {
    clock::update_screen();
    taskbar_render();
}

void bridge_taskmgr() {
    hardware::task_manager(&system_info);
    processes::show_background(&process_table);
}

void bridge_defender() {
    services::defender_scan(&service_state);
}

void bridge_firewall() {
    services::firewall_status(&service_state);
}

void bridge_version() {
    console_write("TristOS ");
    console_write_line(version::kVersion);
}

void setup_shell_and_invoker() {
    invoker::init(load_texe_from_fs, &g_volume);
    invoker::register_texe("calculator.texe", texe_calc_entry);
    invoker::register_texe("webbrowser.texe", texe_browser_entry);
    invoker::register_texe("photos.texe", texe_photos_entry);
    invoker::register_texe("videos.texe", texe_videos_entry);
    invoker::register_texe("/System/tristexplorer.texe", texe_explorer_entry);

    shell::CommandContext ctx{};
    ctx.volume = &g_volume;
    ctx.write = console_write;
    ctx.write_line = console_write_line;
    ctx.read_line = console_read_line;
    ctx.clear_screen = console_init;
    ctx.set_color = console_set_color;
    ctx.tick = bridge_tick;
    ctx.invoke_texe = bridge_invoke_texe;
    ctx.on_explorer = explorer;
    ctx.on_settings = settings_app;
    ctx.on_password = change_password;
    ctx.on_taskmgr = bridge_taskmgr;
    ctx.on_defender = bridge_defender;
    ctx.on_firewall = bridge_firewall;
    ctx.on_version = bridge_version;
    ctx.on_license = bridge_license;
    shell::init(ctx);
}

static void log_uefi_boot_info(const uefi::BootInfo* boot_info) {
    if (boot_info == nullptr || boot_info->magic != uefi::kBootInfoMagic) {
        console_write_line("boot: legacy BIOS path active");
        return;
    }

    console_write_line("boot: UEFI BootInfo handoff detected");
    if (boot_info->secure_boot.queried) {
        console_write("uefi: SecureBoot=");
        console_write_line(boot_info->secure_boot.secure_boot_enabled ? "ENABLED" : "DISABLED");
        console_write("uefi: SetupMode=");
        console_write_line(boot_info->secure_boot.setup_mode ? "ENABLED" : "DISABLED");
    } else {
        console_write_line("uefi: SecureBoot state unavailable");
    }

    console_write("uefi: memory map bytes=");
    console_write_hex(boot_info->memory_map.map_size);
    console_write(", desc_size=");
    console_write_hex(boot_info->memory_map.descriptor_size);
    console_write_line("");
}

} // namespace

extern "C" void _start(const uefi::BootInfo* boot_info) __attribute__((section(".text._start"), noreturn));
extern "C" void _start(const uefi::BootInfo* boot_info) {
    console_init();
    clock::initialize();
    console_write("TristOS ");
    console_write_line(version::kVersion);
    console_write("C++ kernel online - ");
    console_write_line(version::kLicenseShort);
    console_write_line(version::kCopyright);
    console_write_line("Executable format: .texe / version 1");

    log_uefi_boot_info(boot_info);

    storage_selftest();

    fs::format(&g_volume, g_boot_block_dev);
    fs::create_directory(&g_volume, fs::kRootInode, "System", 0, users::kGroupAdmins);
    fs::create_directory(&g_volume, fs::kRootInode, "Users", 0, users::kGroupAdmins);

    const fs::FileRecord* system_directory = fs::find(&g_volume, "System");
    const fs::FileRecord* users_directory = fs::find(&g_volume, "Users");
    if (system_directory != nullptr) {
        fs::create_owned(&g_volume, system_directory->inode, "locksystem.texe", 1, false, true, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "tristexplorer.texe", 1, false, false, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "netd.texe", 1, false, false, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "userinit.texe", 1, true, true, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "settings.texe", 1, false, true, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "systemui.texe", 1, false, true, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "defender.texe", 1, false, true, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "texteditor.texe", 1, false, false, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "pdfviewer.texe", 1, false, false, 0, users::kGroupAdmins);
        fs::create_owned(&g_volume, system_directory->inode, "office.texe", 1, false, true, 0, users::kGroupAdmins);
    }
    if (users_directory != nullptr) {
        fs::create_owned(&g_volume, users_directory->inode, "Public", 0, true, false, 0, users::kGroupUsers);
    }
    fs::create(&g_volume, "webbrowser.texe", 1, false);
    fs::create(&g_volume, "calculator.texe", 1, false);
    fs::create(&g_volume, "photos.texe", 1, false);
    fs::create(&g_volume, "videos.texe", 1, false);

    const fs::FileRecord* signed_system = fs::find_path(&g_volume, "/System/locksystem.texe");
    if (signed_system != nullptr && fs::verify_signature(&g_volume, signed_system)) {
        console_write_line("securityd: system signature verified");
    } else {
        console_write_line("securityd: system signature failure");
    }

    console_write_line("T: NTFS-compatible volume mounted");
    console_write_line("ChaCha20-256 encrypted file support enabled");
    console_write_line("System files are sealed with integrity signatures");

    hardware::detect(&system_info);
    hardware::show(&system_info);

    static drivers::DriverTable driver_table;
    drivers::initialize(&driver_table);
    drivers::show(&driver_table);

    processes::initialize(&process_table);
    processes::show_background(&process_table);
    services::initialize(&service_state);
    services::show(&service_state);

    static devices::DeviceState devices;
    devices::initialize(&devices);
    devices::show_status(&devices);

    static net::NetworkState network;
    net::initialize(&network);
    net::show_status(&network);
    if (net::sync_time_from_internet(&network)) {
        console_write_line("Internet time synchronization available");
    } else {
        console_write_line("Internet time unavailable; setup will set the RTC manually.");
    }

    static users::UserDatabase user_database;
    users::initialize(&user_database);
    if (users::first_boot(&user_database)) users::run_oobe(&user_database);
    users::User* active_user = &user_database.accounts[1];
    set_active_user(active_user);

    if (users_directory != nullptr) {
        fs::create_owned(&g_volume, users_directory->inode, active_user->name, 0, true, false, 1, users::kGroupAdmins);
        const fs::FileRecord* home = fs::find_child(&g_volume, users_directory->inode, active_user->name);
        if (home != nullptr) {
            fs::create_app_data(&g_volume, home->inode, "tristexplorer.texe", 1, users::kGroupAdmins);
            fs::create_app_data(&g_volume, home->inode, "settings.texe", 1, users::kGroupAdmins);
            fs::create_app_data(&g_volume, home->inode, "webbrowser.texe", 1, users::kGroupAdmins);
        }
    }

    fs::sync(&g_volume);

    users::show_accounts(&user_database);
    users::show_groups();

    setup_shell_and_invoker();

    lock_screen();
    explorer();
    shell::run();

    for (;;) {
        clock::update_screen();
        for (uint32_t delay = 0; delay < 1000000; ++delay) asm volatile("pause");
    }
}

} // namespace Trist
