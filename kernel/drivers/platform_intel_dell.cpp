// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/platform_intel_dell.hpp"
#include "drivers/pci.hpp"
#include "hardware.hpp"
#include "kernel.hpp"

namespace trist::drivers::platform_intel_dell {
namespace {

PlatformInfo g_info{};

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

bool contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle) return false;
    auto lower = [](char c) -> char {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (size_t i = 0; hay[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && hay[i + j] != '\0' && lower(hay[i + j]) == lower(needle[j])) ++j;
        if (needle[j] == '\0') return true;
    }
    return false;
}

inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo = 0, hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

const char* identify_intel_arch(uint8_t fam, uint8_t mod) {
    if (fam != 6) return "Intel x86-64";
    switch (mod) {
        case 0x3Cu: case 0x45u: case 0x46u: return "Haswell";
        case 0x3Du: case 0x47u:             return "Broadwell";
        case 0x4Eu: case 0x5Eu:             return "Skylake";
        case 0x8Eu: case 0x9Eu:             return "Kaby/Coffee/Whiskey Lake";
        case 0xA5u: case 0xA6u:             return "Comet Lake";
        case 0x7Au:                         return "Gemini Lake (Goldmont+)";
        case 0x7Du: case 0x7Eu:             return "Ice Lake";
        case 0x8Cu: case 0x8Du:             return "Tiger Lake";
        case 0x97u: case 0x9Au:             return "Alder Lake";
        case 0xB7u: case 0xBAu: case 0xBFu: return "Raptor Lake";
        case 0xAAu: case 0xACu:             return "Meteor Lake";
        case 0xC6u:                         return "Arrow Lake";
        default:                            return "Intel Core/Xeon/Celeron";
    }
}

const char* identify_intel_pch(uint16_t did) {
    switch (did) {
        case 0xA145u: case 0xA149u: return "Intel 100-Series (H170/Q170/Z170)";
        case 0xA2C5u: case 0xA2C6u: case 0xA2C8u: case 0xA2C9u: return "Intel 200-Series (Z270/Q270/B250)";
        case 0xA304u: case 0xA305u: case 0xA306u: case 0xA308u: case 0xA30Du: return "Intel 300-Series (H370/Q370/Z390)";
        case 0x9D4Eu: case 0x9D58u: return "Intel Sunrise Point-LP (Latitude/XPS)";
        case 0x0684u: case 0x0685u: case 0x0687u: case 0x0284u: return "Intel 400-Series (Comet Lake PCH)";
        case 0x4384u: case 0x4385u: case 0x4387u: case 0xA082u: return "Intel 500-Series (Rocket/Tiger Lake PCH)";
        case 0x7A84u: case 0x7A86u: case 0x7A87u: case 0x5182u: return "Intel 600-Series (Alder Lake PCH)";
        case 0x7A04u: case 0x7A06u: case 0x519Du: case 0x5481u: return "Intel 700-Series (Raptor Lake PCH)";
        case 0x31E8u: return "Intel Gemini Lake SoC LPC";
        default: return "Intel PCH LPC/eSPI Chipset";
    }
}

} // namespace

void probe() {
    g_info = PlatformInfo{};

    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid(0, 0, &a, &b, &c, &d);
    const uint32_t max_leaf = a;
    char vendor[13]{};
    *reinterpret_cast<uint32_t*>(vendor + 0) = b;
    *reinterpret_cast<uint32_t*>(vendor + 4) = d;
    *reinterpret_cast<uint32_t*>(vendor + 8) = c;
    g_info.is_intel_cpu = (vendor[0] == 'G' && vendor[4] == 'n' && vendor[7] == 'I');

    if (max_leaf >= 1) {
        cpuid(1, 0, &a, &b, &c, &d);
        g_info.cpu_family = static_cast<uint8_t>(((a >> 8) & 0xFu) + ((a >> 20) & 0xFFu));
        g_info.cpu_model = static_cast<uint8_t>(((a >> 4) & 0xFu) | (((a >> 16) & 0xFu) << 4));
    }
    if (g_info.is_intel_cpu) {
        cstr_copy(g_info.cpu_arch_name, sizeof(g_info.cpu_arch_name), identify_intel_arch(g_info.cpu_family, g_info.cpu_model));
        if (max_leaf >= 0x16u) {
            cpuid(0x16u, 0, &a, &b, &c, &d);
            g_info.base_mhz = static_cast<uint16_t>(a & 0xFFFFu);
            g_info.turbo_max_mhz = static_cast<uint16_t>(b & 0xFFFFu);
        }
        g_info.tjmax_c = 100u;
        // Try MSR_TEMPERATURE_TARGET (0x1A2) bits 23:16 when CPUID Thermal Sensor (leaf 6) is present
        if (max_leaf >= 0x06u) {
            cpuid(0x06u, 0, &a, &b, &c, &d);
            if ((a & 1u) != 0) {
                const uint64_t ttarget = rdmsr(0x1A2u);
                const uint8_t tj = static_cast<uint8_t>((ttarget >> 16) & 0xFFu);
                if (tj >= 70u && tj <= 125u) g_info.tjmax_c = tj;

                const uint64_t therm = rdmsr(0x19Cu);
                if ((therm & (1ULL << 31)) != 0) {
                    const int16_t delta = static_cast<int16_t>((therm >> 16) & 0x7Fu);
                    g_info.pkg_temp_c = static_cast<int16_t>(g_info.tjmax_c) - delta;
                    g_info.thermal_valid = true;
                }
            }
        }
    } else {
        cstr_copy(g_info.cpu_arch_name, sizeof(g_info.cpu_arch_name), vendor);
    }

    // Scan Intel PCH / Board PCI Controllers & Storage (SATA AHCI, NVMe, VMD, MEI, SMBus, SerialIO)
    for (size_t i = 0; i < pci::device_count(); ++i) {
        const auto* dev = pci::get_device(i);
        if (!dev) continue;
        if (dev->vendor_id == 0x8086u) {
            if (dev->class_code == 0x06u && dev->subclass == 0x01u) {
                g_info.is_intel_board_or_pch = true;
                g_info.pch_device_id = dev->device_id;
                cstr_copy(g_info.pch_name, sizeof(g_info.pch_name), identify_intel_pch(dev->device_id));
            } else if (dev->class_code == 0x07u && dev->subclass == 0x80u) {
                g_info.has_mei = true;
            } else if (dev->class_code == 0x0Cu && dev->subclass == 0x05u) {
                g_info.has_smbus = true;
            } else if (dev->class_code == 0x0Cu && dev->subclass == 0x80u) {
                g_info.has_serial_io = true;
            } else if (dev->class_code == 0x11u && dev->subclass == 0x80u) {
                g_info.has_dptf_thermal = true;
            }
        }
        if (dev->class_code == 0x01u && dev->subclass == 0x06u) g_info.has_ahci = true;
        if (dev->class_code == 0x01u && dev->subclass == 0x08u) g_info.has_nvme = true;
        if (dev->class_code == 0x01u && dev->subclass == 0x04u) g_info.has_vmd_raid = true;
    }

    // Match Dell PC / Intel Desktop Board SMBIOS Identity
    const auto* sys = system_info();
    if (sys != nullptr) {
        const bool dell_vend = contains_ci(sys->system_vendor, "Dell") ||
                               contains_ci(sys->motherboard_vendor, "Dell") ||
                               contains_ci(sys->bios_vendor, "Dell");
        g_info.is_dell_pc = dell_vend;

        if (contains_ci(sys->system_product, "OptiPlex") || contains_ci(sys->motherboard_model, "OptiPlex")) {
            g_info.dell_family = DellFamily::OptiPlex;
            g_info.is_dell_pc = true;
        } else if (contains_ci(sys->system_product, "Latitude") || contains_ci(sys->motherboard_model, "Latitude")) {
            g_info.dell_family = DellFamily::Latitude;
            g_info.is_dell_pc = true;
            g_info.is_dell_laptop = true;
        } else if (contains_ci(sys->system_product, "Precision") || contains_ci(sys->motherboard_model, "Precision")) {
            g_info.dell_family = DellFamily::Precision;
            g_info.is_dell_pc = true;
        } else if (contains_ci(sys->system_product, "XPS") || contains_ci(sys->motherboard_model, "XPS")) {
            g_info.dell_family = DellFamily::Xps;
            g_info.is_dell_pc = true;
            g_info.is_dell_laptop = true;
        } else if (contains_ci(sys->system_product, "Inspiron") || contains_ci(sys->motherboard_model, "Inspiron")) {
            g_info.dell_family = DellFamily::Inspiron;
            g_info.is_dell_pc = true;
            g_info.is_dell_laptop = true;
        } else if (contains_ci(sys->system_product, "Vostro") || contains_ci(sys->motherboard_model, "Vostro")) {
            g_info.dell_family = DellFamily::Vostro;
            g_info.is_dell_pc = true;
        } else if (contains_ci(sys->system_product, "PowerEdge")) {
            g_info.dell_family = DellFamily::PowerEdge;
            g_info.is_dell_pc = true;
        } else if (dell_vend) {
            g_info.dell_family = DellFamily::OtherDell;
        }

        const char* psrc = sys->system_product[0] ? sys->system_product : sys->motherboard_model;
        cstr_copy(g_info.oem_model_summary, sizeof(g_info.oem_model_summary), psrc);

        if (contains_ci(sys->motherboard_vendor, "Intel") || contains_ci(sys->system_vendor, "Intel") ||
            contains_ci(sys->system_product, "NUC")) {
            g_info.is_intel_board_or_pch = true;
        }
    }
}

const PlatformInfo& info() { return g_info; }

void show_summary() {
    console_write_line("=== Intel Board & Dell PC Platform Support ===");
    console_write("CPU Arch: "); console_write(g_info.cpu_arch_name);
    if (g_info.base_mhz > 0) {
        console_write("  Base="); console_write_dec(g_info.base_mhz); console_write("MHz");
    }
    if (g_info.turbo_max_mhz > 0) {
        console_write("  Turbo="); console_write_dec(g_info.turbo_max_mhz); console_write("MHz");
    }
    if (g_info.thermal_valid) {
        console_write("  Temp="); console_write_dec(static_cast<uint64_t>(g_info.pkg_temp_c > 0 ? g_info.pkg_temp_c : 0));
        console_write("C");
    }
    console_write_line("");

    if (g_info.is_intel_board_or_pch) {
        console_write("Intel PCH/Board: ");
        console_write(g_info.pch_name[0] ? g_info.pch_name : "Intel Chipset");
        console_write("  MEI="); console_write(g_info.has_mei ? "yes" : "no");
        console_write(" SMBus="); console_write(g_info.has_smbus ? "yes" : "no");
        console_write(" AHCI="); console_write(g_info.has_ahci ? "yes" : "no");
        console_write(" NVMe="); console_write_line(g_info.has_nvme ? "yes" : "no");
    }

    if (g_info.is_dell_pc) {
        console_write("Dell PC Hardware: ");
        console_write(g_info.oem_model_summary);
        console_write_line(g_info.is_dell_laptop ? " (Dell Laptop EC/Battery enabled)" : " (Dell Desktop/Workstation)");
    }
}

} // namespace trist::drivers::platform_intel_dell
