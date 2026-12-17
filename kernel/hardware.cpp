// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "hardware.hpp"
#include "kernel.hpp"
#include "pmm.hpp"
#include "storage.hpp"
#include "uefi_boot.hpp"

namespace trist::hardware {

struct E820Entry { uint64_t base; uint64_t length; uint32_t type; uint32_t attributes; } __attribute__((packed));

static void copy_text(char* dst, const char* src, uint32_t capacity) {
    uint32_t i = 0;
    for (; i + 1 < capacity && src[i] != 0; ++i) dst[i] = src[i];
    dst[i] = 0;
}

static void append(char* dst, const char* src, uint32_t capacity) {
    uint32_t length = 0;
    while (length + 1 < capacity && dst[length] != 0) ++length;
    for (uint32_t i = 0; length + i + 1 < capacity && src[i] != 0; ++i) dst[length + i] = src[i];
    dst[length + 1 < capacity ? length : capacity - 1] = 0;
}

static void cpuid(uint32_t leaf, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(0));
}

static void detect_cpu_brand(SystemInfo* info) {
    uint32_t a, b, c, d;
    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a < 0x80000004u) {
        copy_text(info->cpu_brand, info->cpu_vendor, sizeof(info->cpu_brand));
        return;
    }
    uint32_t words[12]{};
    for (uint32_t i = 0; i < 3; ++i) {
        cpuid(0x80000002u + i, &words[i * 4 + 0], &words[i * 4 + 1], &words[i * 4 + 2], &words[i * 4 + 3]);
    }
    const char* raw = reinterpret_cast<const char*>(words);
    size_t start = 0;
    while (start < 48 && raw[start] == ' ') ++start;
    size_t dst = 0;
    while (start < 48 && dst + 1 < sizeof(info->cpu_brand) && raw[start] != '\0') {
        info->cpu_brand[dst++] = raw[start++];
    }
    info->cpu_brand[dst] = '\0';
}

static bool equal(const char* left, const char* right) {
    uint32_t i = 0;
    while (left[i] != 0 && left[i] == right[i]) ++i;
    return left[i] == 0 && right[i] == 0;
}

static const char* smbios_string(const uint8_t* structure, uint8_t index) {
    if (index == 0) return "Unknown";
    const char* text = reinterpret_cast<const char*>(structure + structure[1]);
    for (uint8_t current = 1; current < index && *text != 0; ++current) {
        while (*text != 0) ++text;
        ++text;
    }
    return *text == 0 ? "Unknown" : text;
}

static bool parse_smbios_table(const uint8_t* table, uint32_t total_len, uint16_t max_count, SystemInfo* info) {
    if (!table) return false;
    bool found_any = false;
    const uint8_t* cur = table;
    const uint8_t* end = (total_len > 0) ? (table + total_len) : nullptr;
    for (uint16_t i = 0; i < max_count; ++i) {
        if (end && cur + 4 > end) break;
        if (cur[1] < 4) break;
        if (cur[0] == 0 && cur[1] >= 6) { // BIOS Info (Type 0)
            copy_text(info->bios_vendor, smbios_string(cur, cur[4]), sizeof(info->bios_vendor));
            copy_text(info->bios_version, smbios_string(cur, cur[5]), sizeof(info->bios_version));
            found_any = true;
        } else if (cur[0] == 1 && cur[1] >= 6) { // System Info (Type 1)
            copy_text(info->system_vendor, smbios_string(cur, cur[4]), sizeof(info->system_vendor));
            copy_text(info->system_product, smbios_string(cur, cur[5]), sizeof(info->system_product));
            found_any = true;
        } else if (cur[0] == 2 && cur[1] >= 6) { // Baseboard (Type 2)
            copy_text(info->motherboard_vendor, smbios_string(cur, cur[4]), sizeof(info->motherboard_vendor));
            copy_text(info->motherboard_model, smbios_string(cur, cur[5]), sizeof(info->motherboard_model));
            found_any = true;
        }
        if (cur[0] == 127) break;
        const uint8_t* next = cur + cur[1];
        while ((!end || next + 1 < end) && (next[0] != 0 || next[1] != 0)) ++next;
        cur = next + 2;
    }
    return found_any;
}

static void detect_board(SystemInfo* info, uint64_t boot_info_ptr) {
    info->motherboard_vendor[0] = 0;
    info->motherboard_model[0] = 0;
    info->system_vendor[0] = 0;
    info->system_product[0] = 0;
    info->bios_vendor[0] = 0;
    info->bios_version[0] = 0;

    if (boot_info_ptr != 0) {
        const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
        if (bi->magic == trist::uefi::kBootInfoMagic && bi->smbios_addr != 0) {
            const uint8_t* ep = reinterpret_cast<const uint8_t*>(bi->smbios_addr);
            if (ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '3' && ep[4] == '_') {
                const uint32_t max_sz = *reinterpret_cast<const uint32_t*>(ep + 0x0C);
                const uint64_t taddr = *reinterpret_cast<const uint64_t*>(ep + 0x10);
                if (taddr != 0 && parse_smbios_table(reinterpret_cast<const uint8_t*>(taddr), max_sz, 256, info)) {
                    return;
                }
            } else if (ep[0] == '_' && ep[1] == 'S' && ep[2] == 'M' && ep[3] == '_') {
                const uint16_t max_sz = *reinterpret_cast<const uint16_t*>(ep + 0x16);
                const uint32_t taddr = *reinterpret_cast<const uint32_t*>(ep + 0x18);
                const uint16_t count = *reinterpret_cast<const uint16_t*>(ep + 0x1C);
                if (taddr != 0 && parse_smbios_table(reinterpret_cast<const uint8_t*>(taddr), max_sz, count, info)) {
                    return;
                }
            }
        }
    }

    for (uintptr_t address = 0xf0000; address < 0x100000; address += 16) {
        const uint8_t* entry = reinterpret_cast<const uint8_t*>(address);
        if (entry[0] == '_' && entry[1] == 'S' && entry[2] == 'M' && entry[3] == '_') {
            const uint32_t taddr = *reinterpret_cast<const uint32_t*>(entry + 0x18);
            const uint16_t count = *reinterpret_cast<const uint16_t*>(entry + 0x1c);
            if (taddr != 0 && parse_smbios_table(reinterpret_cast<const uint8_t*>(taddr), 0, count, info)) {
                return;
            }
        }
    }
    if (info->motherboard_vendor[0] == 0) copy_text(info->motherboard_vendor, "Unknown manufacturer", sizeof(info->motherboard_vendor));
    if (info->motherboard_model[0] == 0) copy_text(info->motherboard_model, "Unknown motherboard", sizeof(info->motherboard_model));
}

void detect(SystemInfo* info, uint64_t boot_info_ptr) {
    uint32_t a, b, c, d;
    cpuid(0, &a, &b, &c, &d);
    *reinterpret_cast<uint32_t*>(info->cpu_vendor + 0) = b;
    *reinterpret_cast<uint32_t*>(info->cpu_vendor + 4) = d;
    *reinterpret_cast<uint32_t*>(info->cpu_vendor + 8) = c;
    info->cpu_vendor[12] = 0;
    detect_cpu_brand(info);

    cpuid(1, &a, &b, &c, &d);
    info->logical_cpus = (b >> 16) & 0xFFu;
    if (info->logical_cpus == 0) info->logical_cpus = 1;

    info->uefi_boot = (boot_info_ptr != 0);
    info->ram_bytes = pmm::total_memory_bytes();
    if (info->ram_bytes == 0) {
        uint16_t count = *reinterpret_cast<volatile uint16_t*>(0x7000);
        const E820Entry* entries = reinterpret_cast<const E820Entry*>(0x7002);
        for (uint16_t i = 0; i < count; ++i) if (entries[i].type == 1) info->ram_bytes += entries[i].length;
    }

    info->storage_bytes = 0;
    info->storage_known = false;
    for (size_t i = 0; i < storage::device_count(); ++i) {
        storage::BlockDevice* dev = storage::get_device_by_index(i);
        if (!dev) continue;
        if (dev->info().kind == storage::DeviceKind::RamDisk ||
            dev->info().kind == storage::DeviceKind::InitrdImage) {
            continue;
        }
        info->storage_bytes += dev->info().total_bytes();
        info->storage_known = true;
    }
    if (!info->storage_known) {
        uint64_t sectors = *reinterpret_cast<volatile uint64_t*>(0x7310);
        info->storage_known = sectors != 0;
        info->storage_bytes = sectors * 512;
    }

    detect_board(info, boot_info_ptr);
    info->system_name[0] = 0;
    append(info->system_name, "TRISTOS-", sizeof(info->system_name));
    if (equal(info->cpu_vendor, "AuthenticAMD")) append(info->system_name, "AMD-", sizeof(info->system_name));
    else if (equal(info->cpu_vendor, "GenuineIntel")) append(info->system_name, "INTEL-", sizeof(info->system_name));
    else append(info->system_name, "X64-", sizeof(info->system_name));
    append(info->system_name, info->motherboard_model, sizeof(info->system_name));
}

void show(const SystemInfo* info) {
    console_write("CPU: "); console_write_line(info->cpu_brand[0] ? info->cpu_brand : info->cpu_vendor);
    console_write("RAM MiB: "); console_write_dec(info->ram_bytes / (1024ULL * 1024ULL)); console_write_line("");
    console_write("Storage MiB: ");
    if (info->storage_known) {
        console_write_dec(info->storage_bytes / (1024ULL * 1024ULL));
        console_write_line("");
    } else {
        console_write_line("unknown");
    }
    console_write("Motherboard manufacturer: "); console_write_line(info->motherboard_vendor);
    console_write("Motherboard model: "); console_write_line(info->motherboard_model);
    if (info->system_vendor[0] != 0 || info->system_product[0] != 0) {
        console_write("System OEM/Model: ");
        console_write(info->system_vendor[0] ? info->system_vendor : "Unknown");
        console_write(" ");
        console_write_line(info->system_product[0] ? info->system_product : "");
    }
    if (info->bios_vendor[0] != 0) {
        console_write("BIOS: "); console_write(info->bios_vendor);
        if (info->bios_version[0] != 0) { console_write(" rev "); console_write(info->bios_version); }
        console_write_line("");
    }
    console_write("System name: "); console_write_line(info->system_name);
}

void task_manager(const SystemInfo* info) {
    console_write_line("Task Manager");
    console_write_line("  PID  NAME              STATE");
    console_write_line("  1    kernel            running");
    console_write_line("  2    locksystem.texe   running");
    console_write_line("  3    tristexplorer.texe running");
    console_write_line("  4    netd.texe         waiting");
    show(info);
}

}
