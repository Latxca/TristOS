// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "processes.hpp"
#include "clock.hpp"
#include "cmdhost.hpp"
#include "fs.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "services.hpp"
#include "store_ota.hpp"

namespace trist::processes {
namespace {

bool str_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] + 32) : a[i];
        char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] + 32) : b[i];
        if (ca != cb) return false;
        ++i;
    }
    return a[i] == b[i];
}

void tick_clockd(uint64_t) {
    clock::update_screen();
}

void tick_netd(uint64_t) {
    net::poll();
}

void tick_indexerd(uint64_t) {
    auto* vol = trist::active_volume();
    if (vol && vol->mounted) {
        services::update_file_index(vol);
    }
}

void tick_defenderd(uint64_t) {
    auto* vol = trist::active_volume();
    auto* sec = trist::security_state();
    if (!vol || !vol->mounted || !sec || !sec->defender_enabled) return;
    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        if (vol->records[i].in_use && vol->records[i].system_sealed) {
            if (!fs::verify_signature(vol, &vol->records[i])) {
                services::log_event("defenderd", services::EventSeverity::Security,
                                    "Integrity signature mismatch on sealed file");
                break;
            }
        }
    }
}

void tick_storaged(uint64_t) {
    auto* vol = trist::active_volume();
    if (vol && vol->mounted && vol->dirty) {
        (void)fs::sync(vol);
    }
}

void add_svc(Table* table,
             uint32_t pid,
             const char* name,
             const char* desc,
             bool bg,
             bool prot,
             uint32_t interval_ms,
             ServiceTickFn fn) {
    if (!table || table->count >= kMaxProcesses) return;
    table->entries[table->count++] = {
        pid, name, desc, bg, prot, ServiceState::Running, 0, interval_ms, 0, fn
    };
}

} // namespace

void initialize(Table* table) {
    if (!table) return;
    table->count = 0;

    add_svc(table, 1,  "clockd.texe",       "RTC & taskbar clock daemon",      true,  true,  500,   tick_clockd);
    add_svc(table, 2,  "netd.texe",         "TCP/IP & e1000 packet daemon",    true,  true,  50,    tick_netd);
    add_svc(table, 3,  "deviced.texe",      "PCI & hardware device manager",   true,  true,  0,     nullptr);
    add_svc(table, 4,  "securityd.texe",    "ACL & image signature policy",    true,  true,  0,     nullptr);
    add_svc(table, 5,  "indexerd.texe",     "T: volume search indexer",        true,  false, 5000,  tick_indexerd);
    add_svc(table, 6,  "automountd.texe",   "ATA & RAMDisk auto-mounter",      true,  true,  0,     nullptr);
    add_svc(table, 7,  "taskd.texe",        "Process & PCB monitor",           true,  true,  0,     nullptr);
    add_svc(table, 8,  "wifid.texe",        "IEEE 802.11 profile service",     true,  true,  0,     nullptr);
    add_svc(table, 9,  "bluetoothd.texe",   "Bluetooth pairing manager",       true,  true,  0,     nullptr);
    add_svc(table, 10, "usbd.texe",         "USB host controller service",     true,  true,  0,     nullptr);
    add_svc(table, 11, "firewalld.texe",    "Network packet filter firewall",  true,  true,  0,     nullptr);
    add_svc(table, 12, "defenderd.texe",    "Real-time integrity guard",       true,  true,  10000, tick_defenderd);
    add_svc(table, 13, "updated.texe",      "OS OTA update verification",      true,  true,  15000, store_ota::updated_service_tick);
    add_svc(table, 14, "wallpaperd.texe",   "Desktop theme & backdrop daemon", true,  false, 0,     nullptr);
    add_svc(table, 15, "languaged.texe",    "Locale & codepage 437 service",   true,  false, 0,     nullptr);
    add_svc(table, 16, "printd.texe",       "Document print spooler",          true,  false, 0,     nullptr);
    add_svc(table, 17, "audiod.texe",       "Audio & PC speaker mixer",        true,  false, 0,     nullptr);
    add_svc(table, 18, "videod.texe",       "GPU & codec pipeline service",    true,  false, 0,     nullptr);
    add_svc(table, 19, "photod.texe",       "Image decode & gallery daemon",   true,  false, 0,     nullptr);
    add_svc(table, 20, "pdfd.texe",         "PDF document parser daemon",      true,  false, 0,     nullptr);
    add_svc(table, 21, "backupd.texe",      "Volume snapshot & backup daemon", true,  true,  0,     nullptr);
    add_svc(table, 22, "eventlogd.texe",    "System audit & event logger",     true,  true,  0,     nullptr);
    add_svc(table, 23, "appmodeld.texe",    "TEXE Ring 3 lifecycle host",      true,  true,  0,     nullptr);
    add_svc(table, 24, "powerd.texe",       "ACPI power & thermal monitor",    true,  true,  0,     nullptr);
    add_svc(table, 25, "notifd.texe",       "Desktop notification broker",     true,  false, 0,     nullptr);
    add_svc(table, 26, "clipboardd.texe",   "Cross-app clipboard buffer",      true,  false, 0,     nullptr);
    add_svc(table, 27, "sessiond.texe",     "Logon, lock & user session host", true,  true,  0,     nullptr);
    add_svc(table, 28, "windowd.texe",      "VGA TUI window compositor",       true,  true,  0,     nullptr);
    add_svc(table, 29, "storaged.texe",     "Dirty volume writeback daemon",   true,  true,  8000,  tick_storaged);
    add_svc(table, 30, "cryptd.texe",       "ChaCha20 & SHA-256 provider",     true,  true,  0,     nullptr);
    add_svc(table, 31, "dnsd.texe",         "DNS A-record resolver service",   true,  false, 0,     nullptr);
    add_svc(table, 32, "dhcpd.texe",        "DHCP lease manager",              true,  false, 0,     nullptr);
    add_svc(table, 33, "timed.texe",        "SNTP time sync service",          true,  false, 0,     nullptr);
    add_svc(table, 34, "certd.texe",        "X.509 trust chain validator",     true,  true,  0,     nullptr);
    add_svc(table, 35, "systemui.texe",     "System UI & theme coordinator",   false, true,  0,     nullptr);
    add_svc(table, 36, "tristexplorer.texe","Shell, Taskbar, WM & Explorer",   false, true,  0,     nullptr);
    add_svc(table, 37, "cmdhost.texe",      "Console Host upholding tristcmd", true,  true,  500,   cmdhost::daemon_tick);
    add_svc(table, 38, "tristcmd.texe",     "Primary TristOS command shell",   false, true,  0,     nullptr);

    services::log_event("taskd", services::EventSeverity::Info, "38 system services initialized");
}

void tick_all(Table* table, uint64_t now_ms) {
    if (!table) return;
    for (uint32_t i = 0; i < table->count; ++i) {
        Process& p = table->entries[i];
        if (p.state != ServiceState::Running || p.on_tick == nullptr || p.interval_ms == 0) {
            continue;
        }
        if (now_ms - p.last_tick_ms >= p.interval_ms) {
            p.last_tick_ms = now_ms;
            ++p.tick_count;
            p.on_tick(now_ms);
        }
    }
}

Process* find_service(Table* table, const char* name) {
    if (!table || !name) return nullptr;
    for (uint32_t i = 0; i < table->count; ++i) {
        if (str_eq_ci(table->entries[i].name, name)) {
            return &table->entries[i];
        }
    }
    return nullptr;
}

bool start_service(Table* table, const char* name) {
    Process* p = find_service(table, name);
    if (!p) return false;
    p->state = ServiceState::Running;
    services::log_event("service", services::EventSeverity::Info, p->name);
    return true;
}

bool stop_service(Table* table, const char* name) {
    Process* p = find_service(table, name);
    if (!p || p->protected_process) return false;
    p->state = ServiceState::Stopped;
    services::log_event("service", services::EventSeverity::Warning, p->name);
    return true;
}

bool restart_service(Table* table, const char* name) {
    Process* p = find_service(table, name);
    if (!p) return false;
    p->state = ServiceState::Running;
    p->tick_count = 0;
    p->last_tick_ms = 0;
    services::log_event("service", services::EventSeverity::Info, p->name);
    return true;
}

uint32_t running_count(const Table* table) {
    if (!table) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < table->count; ++i) {
        if (table->entries[i].state == ServiceState::Running) ++n;
    }
    return n;
}

const char* state_name(ServiceState st) {
    switch (st) {
        case ServiceState::Stopped: return "stopped";
        case ServiceState::Running: return "running";
        case ServiceState::Paused:  return "paused";
        default:                    return "unknown";
    }
}

void show_background(const Table* table) {
    if (!table) return;
    console_write("System services (");
    console_write_dec(running_count(table));
    console_write("/");
    console_write_dec(table->count);
    console_write_line(" running):");
    for (uint32_t i = 0; i < table->count; ++i) {
        if (table->entries[i].background) {
            console_write("  [");
            console_write(state_name(table->entries[i].state));
            console_write("] ");
            console_write(table->entries[i].name);
            console_write(" - ");
            console_write_line(table->entries[i].description);
        }
    }
}

} // namespace trist::processes
