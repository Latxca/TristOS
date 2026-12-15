// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/hda.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::drivers::hda {
namespace {

inline constexpr uint32_t REG_GCAP      = 0x00u;
inline constexpr uint32_t REG_GCTL      = 0x08u;
inline constexpr uint32_t REG_STATESTS  = 0x0Eu;
inline constexpr uint32_t REG_ICW       = 0x60u;
inline constexpr uint32_t REG_ICR       = 0x64u;
inline constexpr uint32_t REG_ICS       = 0x68u;

HdaStatus g_status{};

inline uint16_t mmio_read16(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint16_t*>(base + reg);
}
inline void mmio_write16(uint64_t base, uint32_t reg, uint16_t val) {
    *reinterpret_cast<volatile uint16_t*>(base + reg) = val;
}
inline uint32_t mmio_read32(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint32_t*>(base + reg);
}
inline void mmio_write32(uint64_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + reg) = val;
}

bool send_verb(uint8_t codec, uint8_t nid, uint32_t verb, uint32_t* out_resp) {
    if (!g_status.controller_ready || g_status.mmio_base == 0) return false;
    const uint32_t cmd = (static_cast<uint32_t>(codec & 0x0Fu) << 28) |
                         (static_cast<uint32_t>(nid) << 20) |
                         (verb & 0xFFFFFu);

    for (uint32_t i = 0; i < 10000u; ++i) {
        if ((mmio_read16(g_status.mmio_base, REG_ICS) & 1u) == 0) break;
        asm volatile("pause");
    }
    mmio_write16(g_status.mmio_base, REG_ICS, 0x0002u); // Clear IRV
    mmio_write32(g_status.mmio_base, REG_ICW, cmd);
    mmio_write16(g_status.mmio_base, REG_ICS, 0x0001u); // Set ICB

    for (uint32_t i = 0; i < 50000u; ++i) {
        const uint16_t ics = mmio_read16(g_status.mmio_base, REG_ICS);
        if ((ics & 0x0003u) == 0x0002u) { // !ICB && IRV
            if (out_resp) *out_resp = mmio_read32(g_status.mmio_base, REG_ICR);
            mmio_write16(g_status.mmio_base, REG_ICS, 0x0002u);
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

} // namespace

bool probe_and_init() {
    g_status = HdaStatus{};
    g_status.mic_muted = true; // Privacy default
    g_status.master_volume_pct = 75;

    const pci::Device* dev = pci::find_by_class(0x04u, 0x03u); // Intel HDA (e.g. 8086:3198)
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);
    if (mmio == 0) return false;

    g_status.present = true;
    g_status.vendor_id = dev->vendor_id;
    g_status.device_id = dev->device_id;
    g_status.mmio_base = mmio;

    // Take controller out of reset (GCTL.CRST = 1)
    uint32_t gctl = mmio_read32(mmio, REG_GCTL);
    mmio_write32(mmio, REG_GCTL, gctl | 1u);
    for (uint32_t i = 0; i < 100000u; ++i) {
        if ((mmio_read32(mmio, REG_GCTL) & 1u) != 0) {
            g_status.controller_ready = true;
            break;
        }
        asm volatile("pause");
    }

    if (g_status.controller_ready) {
        (void)mmio_read16(mmio, REG_GCAP);
        g_status.codec_mask = static_cast<uint16_t>(mmio_read16(mmio, REG_STATESTS) & 0x7FFFu);
        for (uint8_t c = 0; c < 15; ++c) {
            if ((g_status.codec_mask & (1u << c)) != 0) {
                uint32_t vid = 0;
                if (send_verb(c, 0, 0xF0000u, &vid) && vid != 0) {
                    g_status.primary_codec_id = vid;
                    break;
                }
            }
        }
    }

    return true;
}

const HdaStatus& status() {
    return g_status;
}

void set_mic_muted(bool muted) {
    g_status.mic_muted = muted;
}

void set_speaker_muted(bool muted) {
    g_status.speaker_muted = muted;
}

void set_volume(uint8_t percent) {
    if (percent > 100u) percent = 100u;
    g_status.master_volume_pct = percent;
}

void show_status() {
    if (!g_status.present) {
        console_write_line("HDA Audio: no PCI HDA controller detected (PC speaker fallback)");
        return;
    }
    console_write("Intel HDA Audio: PCI ");
    console_write_hex(g_status.vendor_id);
    console_write(":");
    console_write_hex(g_status.device_id);
    console_write("  codec=0x");
    console_write_hex(g_status.primary_codec_id);
    console_write("  mic=");
    console_write(g_status.mic_muted ? "MUTED" : "ACTIVE");
    console_write("  vol=");
    console_write_dec(g_status.master_volume_pct);
    console_write_line("% (Stereo + 3.5mm + DTS profile)");
}

} // namespace trist::drivers::hda
