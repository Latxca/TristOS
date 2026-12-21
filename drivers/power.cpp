// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/power.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/platform_intel_dell.hpp"
#include "kernel.hpp"
#include "security_vault.hpp"
#include "uefi_boot.hpp"
#include <stddef.h>

namespace trist::drivers::power {
namespace {

struct __attribute__((packed)) AcpiRsdp {
    char sig[8];
    uint8_t checksum;
    char oem_id[6];
    uint8_t rev;
    uint32_t rsdt_addr;
    uint32_t len;
    uint64_t xsdt_addr;
    uint8_t ext_checksum;
    uint8_t rsvd[3];
};

struct __attribute__((packed)) AcpiSdt {
    char sig[4];
    uint32_t len;
    uint8_t rev;
    uint8_t checksum;
    char oem_id[6];
    char oem_table_id[8];
    uint32_t oem_rev;
    uint32_t creator_id;
    uint32_t creator_rev;
};

BatteryStatus g_status{};
uint32_t g_pm1b_cnt_port = 0;
uint16_t g_slp_typb = 0;
uint8_t  g_reset_space = 0;
uint64_t g_reset_addr = 0;
uint8_t  g_reset_val = 0;
bool     g_has_reset_reg = false;

inline void outb(uint16_t p, uint8_t v) { asm volatile("outb %0, %1" : : "a"(v), "Nd"(p)); }
inline void outw(uint16_t p, uint16_t v) { asm volatile("outw %0, %1" : : "a"(v), "Nd"(p)); }
inline uint8_t inb(uint16_t p) { uint8_t v; asm volatile("inb %1, %0" : "=a"(v) : "Nd"(p)); return v; }

bool match4(const char* a, const char* b) {
    return a[0] == b[0] && a[1] == b[1] && a[2] == b[2] && a[3] == b[3];
}
bool match8(const char* a, const char* b) {
    for (int i = 0; i < 8; ++i) if (a[i] != b[i]) return false;
    return true;
}

const AcpiRsdp* find_rsdp(uint64_t boot_info_ptr) {
    if (boot_info_ptr != 0) {
        const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
        if (bi->magic == trist::uefi::kBootInfoMagic && bi->acpi_rsdp_addr != 0) {
            const auto* r = reinterpret_cast<const AcpiRsdp*>(bi->acpi_rsdp_addr);
            if (match8(r->sig, "RSD PTR ")) return r;
        }
    }
    for (uintptr_t p = 0xE0000; p < 0x100000; p += 16) {
        const auto* r = reinterpret_cast<const AcpiRsdp*>(p);
        if (match8(r->sig, "RSD PTR ")) return r;
    }
    return nullptr;
}

const AcpiSdt* find_table(const AcpiRsdp* rsdp, const char* sig4) {
    if (!rsdp) return nullptr;
    if (rsdp->rev >= 2 && rsdp->xsdt_addr != 0) {
        const auto* xsdt = reinterpret_cast<const AcpiSdt*>(rsdp->xsdt_addr);
        if (match4(xsdt->sig, "XSDT") && xsdt->len >= sizeof(AcpiSdt)) {
            const size_t n = (xsdt->len - sizeof(AcpiSdt)) / 8;
            const auto* ptrs = reinterpret_cast<const uint64_t*>(rsdp->xsdt_addr + sizeof(AcpiSdt));
            for (size_t i = 0; i < n; ++i) {
                if (ptrs[i] == 0) continue;
                const auto* t = reinterpret_cast<const AcpiSdt*>(ptrs[i]);
                if (match4(t->sig, sig4)) return t;
            }
        }
    }
    if (rsdp->rsdt_addr != 0) {
        const auto* rsdt = reinterpret_cast<const AcpiSdt*>(static_cast<uintptr_t>(rsdp->rsdt_addr));
        if (match4(rsdt->sig, "RSDT") && rsdt->len >= sizeof(AcpiSdt)) {
            const size_t n = (rsdt->len - sizeof(AcpiSdt)) / 4;
            const auto* ptrs = reinterpret_cast<const uint32_t*>(static_cast<uintptr_t>(rsdp->rsdt_addr) + sizeof(AcpiSdt));
            for (size_t i = 0; i < n; ++i) {
                if (ptrs[i] == 0) continue;
                const auto* t = reinterpret_cast<const AcpiSdt*>(static_cast<uintptr_t>(ptrs[i]));
                if (match4(t->sig, sig4)) return t;
            }
        }
    }
    return nullptr;
}

void parse_s5_from_dsdt(const AcpiSdt* dsdt) {
    if (!dsdt || dsdt->len <= sizeof(AcpiSdt)) return;
    const auto* bytes = reinterpret_cast<const uint8_t*>(dsdt) + sizeof(AcpiSdt);
    const size_t len = dsdt->len - sizeof(AcpiSdt);
    for (size_t i = 0; i + 8 < len; ++i) {
        if (bytes[i] == '_' && bytes[i + 1] == 'S' && bytes[i + 2] == '5' && bytes[i + 3] == '_') {
            size_t p = i + 4;
            if (bytes[p] == 0x12u) { // PackageOp
                ++p;
                const uint8_t pkg_lead = bytes[p++];
                const uint8_t follow = static_cast<uint8_t>((pkg_lead >> 6) & 0x3u);
                p += follow;
                if (p < len) ++p; // NumElements
                auto read_int = [&](uint16_t& out) {
                    if (p >= len) return;
                    if (bytes[p] == 0x0Au && p + 1 < len) { out = bytes[p + 1]; p += 2; } // BytePrefix
                    else if (bytes[p] == 0x0Bu && p + 2 < len) {
                        out = static_cast<uint16_t>(bytes[p + 1] | (bytes[p + 2] << 8));
                        p += 3;
                    } else if (bytes[p] <= 1u) {
                        out = bytes[p++];
                    }
                };
                read_int(g_status.slp_typa);
                read_int(g_slp_typb);
                return;
            }
        }
    }
}

bool probe_ec_present() {
    // ACPI Embedded Controller status port 0x66 (0xFF means no EC present)
    const uint8_t st = inb(0x66u);
    return st != 0xFFu;
}

bool ec_wait_ibf_clear() {
    for (uint32_t i = 0; i < 4096u; ++i) {
        if ((inb(0x66u) & 0x02u) == 0) return true;
        asm volatile("pause");
    }
    return false;
}

bool ec_wait_obf_full() {
    for (uint32_t i = 0; i < 4096u; ++i) {
        if ((inb(0x66u) & 0x01u) != 0) return true;
        asm volatile("pause");
    }
    return false;
}

bool ec_read_byte(uint8_t offset, uint8_t* out_val) {
    if (!g_status.ec_present || !out_val) return false;
    if (!ec_wait_ibf_clear()) return false;
    outb(0x66u, 0x80u); // RD_EC
    if (!ec_wait_ibf_clear()) return false;
    outb(0x62u, offset);
    if (!ec_wait_obf_full()) return false;
    *out_val = inb(0x62u);
    return true;
}

} // namespace

void init(uint64_t boot_info_ptr) {
    g_status = BatteryStatus{};
    g_status.ac_online = true;
    g_status.charge_percent = 100;
    g_status.slp_typa = 5;

    const AcpiRsdp* rsdp = find_rsdp(boot_info_ptr);
    const AcpiSdt* fadt = find_table(rsdp, "FACP");
    if (fadt != nullptr && fadt->len >= 116) {
        const auto* raw = reinterpret_cast<const uint8_t*>(fadt);
        g_status.acpi_fadt_found = true;
        g_status.pm1a_cnt_port = *reinterpret_cast<const uint32_t*>(raw + 64);
        g_pm1b_cnt_port = *reinterpret_cast<const uint32_t*>(raw + 68);

        uint64_t dsdt_addr = *reinterpret_cast<const uint32_t*>(raw + 40);
        if (fadt->len >= 148) {
            const uint64_t x_dsdt = *reinterpret_cast<const uint64_t*>(raw + 140);
            if (x_dsdt != 0) dsdt_addr = x_dsdt;
        }
        if (dsdt_addr != 0) {
            parse_s5_from_dsdt(reinterpret_cast<const AcpiSdt*>(dsdt_addr));
        }

        if (fadt->len >= 129 && (raw[112] & 0x04u) == 0) {
            g_reset_space = raw[116];
            g_reset_addr = *reinterpret_cast<const uint64_t*>(raw + 120);
            g_reset_val = raw[128];
            if (g_reset_addr != 0 && (g_reset_space == 1u || g_reset_space == 0u)) {
                g_has_reset_reg = true;
            }
        }
    }

    g_status.ec_present = probe_ec_present();
    refresh();
}

void refresh() {
    const auto& hp = hp_stream::profile();
    const auto& idell = platform_intel_dell::info();
    if (hp.is_hp_stream_14 || idell.is_dell_laptop) {
        g_status.battery_present = true;
        g_status.design_mwh = idell.is_dell_laptop ? 56000 : 41000;
        g_status.ac_watts = idell.is_dell_laptop ? 65 : 45;
        if (g_status.ec_present) {
            uint8_t pct = 0;
            uint8_t ac_st = 0;
            if (ec_read_byte(0x95u, &pct) && pct > 0 && pct <= 100u) {
                g_status.charge_percent = pct;
            }
            if (ec_read_byte(0x96u, &ac_st)) {
                g_status.ac_online = (ac_st & 0x01u) != 0;
            }
        }
    } else if (g_status.ec_present) {
        g_status.battery_present = true;
        g_status.design_mwh = 41000;
        g_status.ac_watts = 45;
    }
}

const BatteryStatus& status() {
    return g_status;
}

void show_status() {
    console_write("ACPI Power: FADT=");
    console_write(g_status.acpi_fadt_found ? "present" : "absent");
    if (g_status.pm1a_cnt_port != 0) {
        console_write("  PM1a=0x"); console_write_hex(g_status.pm1a_cnt_port);
        console_write("  SLP_TYPa="); console_write_dec(g_status.slp_typa);
    }
    console_write("  EC=");
    console_write_line(g_status.ec_present ? "online" : "absent");

    if (g_status.battery_present) {
        console_write("Battery: 3-cell Li-ion ");
        console_write_dec(g_status.design_mwh / 1000u);
        console_write(" Wh  AC=");
        console_write_dec(g_status.ac_watts);
        console_write("W barrel  status=");
        console_write(g_status.ac_online ? "AC/Charging (" : "Discharging (");
        console_write_dec(g_status.charge_percent);
        console_write_line("%)");
    } else {
        console_write_line("Battery: desktop / external AC power");
    }
}

[[noreturn]] void acpi_power_off() {
    trist::security::purge_keys_to_bfu();
    if (g_status.pm1a_cnt_port != 0) {
        const uint16_t cmd_a = static_cast<uint16_t>((g_status.slp_typa << 10) | (1u << 13));
        outw(static_cast<uint16_t>(g_status.pm1a_cnt_port), cmd_a);
        if (g_pm1b_cnt_port != 0) {
            const uint16_t cmd_b = static_cast<uint16_t>((g_slp_typb << 10) | (1u << 13));
            outw(static_cast<uint16_t>(g_pm1b_cnt_port), cmd_b);
        }
    }
    // QEMU / Bochs fallback
    outw(0x604u, 0x2000u);
    outw(0xB004u, 0x2000u);
    for (;;) asm volatile("cli; hlt");
}

[[noreturn]] void reboot() {
    trist::security::purge_keys_to_bfu();
    if (g_has_reset_reg && g_reset_space == 1u) {
        outb(static_cast<uint16_t>(g_reset_addr & 0xFFFFu), g_reset_val);
    }
    // PCI Reset Control Register (0xCF9)
    outb(0xCF9u, 0x02u);
    outb(0xCF9u, 0x06u);
    // 8042 keyboard controller reset pulse
    outb(0x64u, 0xFEu);
    for (;;) asm volatile("cli; hlt");
}

} // namespace trist::drivers::power
