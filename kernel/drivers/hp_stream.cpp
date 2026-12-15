// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/hp_stream.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::drivers::hp_stream {
namespace {

PlatformProfile g_profile{};

inline void cpuid(uint32_t leaf, uint32_t sub, uint32_t* a, uint32_t* b, uint32_t* c, uint32_t* d) {
    asm volatile("cpuid" : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d) : "a"(leaf), "c"(sub));
}

inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo = 0, hi = 0;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

bool contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle) return false;
    auto lower = [](char ch) -> char {
        return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch + ('a' - 'A')) : ch;
    };
    for (size_t i = 0; hay[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && hay[i + j] != '\0' && lower(hay[i + j]) == lower(needle[j])) {
            ++j;
        }
        if (needle[j] == '\0') return true;
    }
    return false;
}

} // namespace

void probe() {
    g_profile = PlatformProfile{};

    const auto* glk_host = pci::find_device(0x8086, 0x31F0);
    const auto* glk_lpc  = pci::find_device(0x8086, 0x31E8);
    const auto* glk_dptf = pci::find_device(0x8086, 0x318C);
    const auto* glk_emmc = pci::find_device(0x8086, 0x31CC);
    const auto* uhd_600  = pci::find_device(0x8086, 0x3185);
    const auto* uhd_600_gt1 = pci::find_device(0x8086, 0x3184);

    g_profile.is_gemini_lake = (glk_host != nullptr || glk_lpc != nullptr || glk_emmc != nullptr ||
                                uhd_600 != nullptr || uhd_600_gt1 != nullptr);
    g_profile.dptf_present = (glk_dptf != nullptr);

    // Check CPUID family/model (Gemini Lake Goldmont Plus = Family 6, Model 0x7A)
    uint32_t a = 0, b = 0, c = 0, d = 0;
    cpuid(0x01, 0, &a, &b, &c, &d);
    const uint32_t family = ((a >> 8) & 0xFu) + ((a >> 20) & 0xFFu);
    const uint32_t model = ((a >> 4) & 0xFu) | (((a >> 16) & 0xFu) << 4);
    if (family == 6 && model == 0x7Au) {
        g_profile.is_gemini_lake = true;
    }
    g_profile.core_count = static_cast<uint8_t>((b >> 16) & 0xFFu);
    if (g_profile.core_count == 0) g_profile.core_count = 1;

    // Query CPUID leaf 0x16 Processor Frequency Info if supported
    uint32_t max_leaf = 0;
    cpuid(0, 0, &max_leaf, &b, &c, &d);
    if (max_leaf >= 0x16u) {
        cpuid(0x16u, 0, &a, &b, &c, &d);
        g_profile.base_mhz = static_cast<uint16_t>(a & 0xFFFFu);
        g_profile.max_burst_mhz = static_cast<uint16_t>(b & 0xFFFFu);
    }

    // Check Brand String for N4000 / HP Stream
    char brand[49]{};
    uint32_t ext_max = 0;
    cpuid(0x80000000u, 0, &ext_max, &b, &c, &d);
    if (ext_max >= 0x80000004u) {
        uint32_t words[12]{};
        for (uint32_t i = 0; i < 3; ++i) {
            cpuid(0x80000002u + i, 0, &words[i * 4 + 0], &words[i * 4 + 1], &words[i * 4 + 2], &words[i * 4 + 3]);
        }
        const char* raw = reinterpret_cast<const char*>(words);
        for (size_t i = 0; i < 48; ++i) brand[i] = raw[i];
        brand[48] = '\0';
        g_profile.is_celeron_n4000 = contains_ci(brand, "N4000") || contains_ci(brand, "N4020");
    }

    if (g_profile.is_celeron_n4000) {
        if (g_profile.base_mhz == 0) g_profile.base_mhz = 1100;
        if (g_profile.max_burst_mhz == 0) g_profile.max_burst_mhz = 2600;
        if (g_profile.core_count < 2) g_profile.core_count = 2;
        g_profile.cache_kb = 4096;
    }

    // Check CPUID 0x06 Digital Thermal Sensor bit 0
    if (max_leaf >= 0x06u) {
        cpuid(0x06u, 0, &a, &b, &c, &d);
        if ((a & 1u) != 0) {
            g_profile.thermal_msr_supported = true;
            const uint64_t therm = rdmsr(0x19Cu);
            if ((therm & (1ULL << 31)) != 0) {
                const uint32_t readout = static_cast<uint32_t>((therm >> 16) & 0x7Fu);
                // Gemini Lake TjMax = 105 C
                g_profile.package_temp_c = static_cast<int16_t>(105 - static_cast<int32_t>(readout));
            }
        }
    }

    // Match HP Stream 14-cb1xx profile (Gemini Lake + eMMC/RTL8822BE/UHD600/HP board)
    const auto* sys = system_info();
    const bool hp_board = (sys != nullptr) &&
        (contains_ci(sys->motherboard_vendor, "HP") || contains_ci(sys->motherboard_vendor, "Hewlett") ||
         contains_ci(sys->motherboard_model, "84FC") || contains_ci(sys->motherboard_model, "Stream"));
    const bool rtl_wifi = (pci::find_device(0x10EC, 0xB822) != nullptr);
    g_profile.is_hp_stream_14 = hp_board || (g_profile.is_gemini_lake && (g_profile.is_celeron_n4000 || rtl_wifi));
}

const PlatformProfile& profile() {
    return g_profile;
}

void show_summary() {
    console_write_line("=== Hardware Compatibility Profile ===");
    console_write("Target Match: ");
    console_write_line(g_profile.is_hp_stream_14
                           ? "HP Stream 14-cb1xx (Gemini Lake 6W TDP)"
                           : (g_profile.is_gemini_lake ? "Intel Gemini Lake SoC" : "Generic x86-64 PC"));
    console_write("CPU Cores: "); console_write_dec(g_profile.core_count);
    if (g_profile.base_mhz > 0) {
        console_write("  Base: "); console_write_dec(g_profile.base_mhz); console_write(" MHz");
    }
    if (g_profile.max_burst_mhz > 0) {
        console_write("  Burst: "); console_write_dec(g_profile.max_burst_mhz); console_write(" MHz");
    }
    console_write_line("");
    if (g_profile.thermal_msr_supported) {
        console_write("SoC Temp: "); console_write_dec(static_cast<uint64_t>(g_profile.package_temp_c > 0 ? g_profile.package_temp_c : 0));
        console_write_line(" C");
    }
    console_write("Intel DPTF Thermal Control: ");
    console_write_line(g_profile.dptf_present ? "detected (8086:318C)" : "inactive");
}

} // namespace trist::drivers::hp_stream
