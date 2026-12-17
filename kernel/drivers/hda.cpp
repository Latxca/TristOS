// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/hda.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"
#include "pmm.hpp"

namespace trist::drivers::hda {
namespace {

inline constexpr uint32_t REG_GCAP      = 0x00u;
inline constexpr uint32_t REG_GCTL      = 0x08u;
inline constexpr uint32_t REG_STATESTS  = 0x0Eu;
inline constexpr uint32_t REG_CORBLBASE = 0x40u;
inline constexpr uint32_t REG_CORBUBASE = 0x44u;
inline constexpr uint32_t REG_CORBCTL   = 0x4Cu;
inline constexpr uint32_t REG_RIRBLBASE = 0x50u;
inline constexpr uint32_t REG_RIRBUBASE = 0x54u;
inline constexpr uint32_t REG_RIRBCTL   = 0x5Cu;
inline constexpr uint32_t REG_ICW       = 0x60u;
inline constexpr uint32_t REG_ICR       = 0x64u;
inline constexpr uint32_t REG_ICS       = 0x68u;

struct __attribute__((packed, aligned(16))) HdaBdlEntry {
    uint64_t addr;
    uint32_t len;
    uint32_t ioc;
};

HdaStatus g_status{};
uint8_t* g_pcm_buf = nullptr;
HdaBdlEntry* g_bdl = nullptr;
uint8_t* g_cap_buf = nullptr;
HdaBdlEntry* g_cap_bdl = nullptr;

inline uint8_t mmio_read8(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint8_t*>(base + reg);
}
inline void mmio_write8(uint64_t base, uint32_t reg, uint8_t val) {
    *reinterpret_cast<volatile uint8_t*>(base + reg) = val;
}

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

void cstr_copy(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

const char* identify_hda_controller(uint16_t vid, uint16_t did) {
    if (vid != 0x8086u) return "PCI HD Audio Controller";
    switch (did) {
        case 0x3198u: return "Intel Gemini Lake HDA";
        case 0x9D70u: case 0x9D71u: return "Intel Sunrise Point-LP HDA (Dell)";
        case 0xA170u: case 0xA2F0u: return "Intel 100/200-Series HDA";
        case 0xA348u: case 0x9DC8u: return "Intel Cannon Lake / 300-Series cAVS";
        case 0x06C8u: case 0x02C8u: return "Intel Comet Lake HDA/cAVS";
        case 0xA0C8u: case 0x43C8u: return "Intel Tiger Lake / 500-Series cAVS";
        case 0x51C8u: case 0x54C8u: case 0x7AD0u: return "Intel Alder/Raptor Lake SOF/HDA";
        case 0x7A50u: case 0x51CAu: return "Intel 700-Series Raptor Lake HDA";
        default:      return "Intel High Definition Audio";
    }
}

const char* identify_codec_name(uint32_t cid) {
    const uint16_t cv = static_cast<uint16_t>(cid >> 16);
    if (cv == 0x10ECu) {
        switch (cid & 0xFFFFu) {
            case 0x0255u: return "Realtek ALC255 (Dell)";
            case 0x0256u: return "Realtek ALC256 (HP/Dell)";
            case 0x0295u: return "Realtek ALC295 (Dell XPS)";
            case 0x0236u: return "Realtek ALC236";
            case 0x0892u: return "Realtek ALC892 Desktop";
            case 0x0897u: return "Realtek ALC897 Board";
            default:      return "Realtek High Definition Codec";
        }
    }
    if (cv == 0x8086u) return "Intel DisplayPort / HDMI Audio";
    if (cv == 0x1013u) return "Cirrus Logic HDA (Dell)";
    if (cv == 0x111Du) return "IDT 92HD Audio (Dell/HP)";
    return "Generic HDA Codec";
}

} // namespace

bool probe_and_init() {
    g_status = HdaStatus{};
    g_status.mic_muted = true; // Privacy default
    g_status.master_volume_pct = 75;

    const pci::Device* dev = pci::find_by_class(0x04u, 0x03u); // HDA
    if (!dev) dev = pci::find_by_class(0x04u, 0x01u);          // Intel SST/cAVS audio
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);
    if (mmio == 0) return false;

    g_status.present = true;
    g_status.vendor_id = dev->vendor_id;
    g_status.device_id = dev->device_id;
    g_status.mmio_base = mmio;
    cstr_copy(g_status.controller_name, sizeof(g_status.controller_name),
              identify_hda_controller(dev->vendor_id, dev->device_id));
    cstr_copy(g_status.codec_name, sizeof(g_status.codec_name), "Probing HDA codec...");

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
        const uint16_t gcap = mmio_read16(mmio, REG_GCAP);
        g_status.iss_count = static_cast<uint8_t>((gcap >> 8) & 0x0Fu);
        g_status.oss_count = static_cast<uint8_t>((gcap >> 12) & 0x0Fu);
        g_status.codec_mask = static_cast<uint16_t>(mmio_read16(mmio, REG_STATESTS) & 0x7FFFu);

        // Initialize CORB/RIRB DMA base registers + BDL PCM output buffers (4096B aligned)
        uint32_t* corb = reinterpret_cast<uint32_t*>(pmm::alloc_frame());
        uint64_t* rirb = reinterpret_cast<uint64_t*>(pmm::alloc_frame());
        g_pcm_buf = reinterpret_cast<uint8_t*>(pmm::alloc_frame());
        g_bdl = reinterpret_cast<HdaBdlEntry*>(pmm::alloc_frame());
        g_cap_buf = reinterpret_cast<uint8_t*>(pmm::alloc_frame());
        g_cap_bdl = reinterpret_cast<HdaBdlEntry*>(pmm::alloc_frame());
        if (corb && rirb) {
            const uint64_t cp = reinterpret_cast<uint64_t>(corb);
            const uint64_t rp = reinterpret_cast<uint64_t>(rirb);
            mmio_write32(mmio, REG_CORBLBASE, static_cast<uint32_t>(cp));
            mmio_write32(mmio, REG_CORBUBASE, static_cast<uint32_t>(cp >> 32));
            mmio_write32(mmio, REG_RIRBLBASE, static_cast<uint32_t>(rp));
            mmio_write32(mmio, REG_RIRBUBASE, static_cast<uint32_t>(rp >> 32));
            mmio_write8(mmio, REG_CORBCTL, 0x02u);
            mmio_write8(mmio, REG_RIRBCTL, 0x02u);
        }
        g_status.pcm_dma_ready = (g_pcm_buf != nullptr && g_bdl != nullptr && g_status.oss_count > 0);
        g_status.capture_dma_ready = (g_cap_buf != nullptr && g_cap_bdl != nullptr && g_status.iss_count > 0);
        if (g_status.capture_dma_ready) {
            g_cap_bdl[0] = {reinterpret_cast<uint64_t>(g_cap_buf), 4096u, 0u};
        }

        for (uint8_t c = 0; c < 15; ++c) {
            if ((g_status.codec_mask & (1u << c)) != 0) {
                uint32_t vid = 0;
                if (send_verb(c, 0, 0xF0000u, &vid) && vid != 0) {
                    if ((vid >> 16) == 0x8086u) {
                        g_status.hdmi_audio_present = true;
                        if (g_status.primary_codec_id == 0) {
                            g_status.primary_codec_id = vid;
                            cstr_copy(g_status.codec_name, sizeof(g_status.codec_name), identify_codec_name(vid));
                        }
                    } else if (g_status.primary_codec_id == 0 || ((g_status.primary_codec_id >> 16) == 0x8086u)) {
                        g_status.primary_codec_id = vid;
                        cstr_copy(g_status.codec_name, sizeof(g_status.codec_name), identify_codec_name(vid));
                    }
                    // Power up AFG (NID 1) + enable Speaker (0x14), Line Out (0x1B/0x15), Headphone (0x21), DMIC (0x12)
                    (void)send_verb(c, 1, 0x70500u, nullptr);
                    (void)send_verb(c, 0x14, 0x70740u, nullptr);
                    (void)send_verb(c, 0x15, 0x70740u, nullptr);
                    (void)send_verb(c, 0x1B, 0x70740u, nullptr);
                    (void)send_verb(c, 0x21, 0x70740u, nullptr);
                    (void)send_verb(c, 0x12, 0x70720u, nullptr);
                }
            }
        }
    }

    return true;
}

const HdaStatus& status() {
    return g_status;
}

bool play_pcm_tone(uint16_t frequency, uint16_t milliseconds) {
    if (!g_status.present || !g_status.controller_ready || !g_status.pcm_dma_ready ||
        g_status.speaker_muted || g_status.codec_mask == 0 || frequency < 20 || milliseconds == 0) {
        return false;
    }

    // Generate 48 kHz 16-bit stereo square wave in 4096-byte cyclic DMA buffer
    constexpr uint32_t kRate = 48000u;
    constexpr uint32_t kFrames = 1024u; // 1024 * 4 bytes = 4096 bytes
    const uint32_t half_period = (kRate / (2u * frequency)) > 0 ? (kRate / (2u * frequency)) : 1u;
    const int16_t amp = static_cast<int16_t>((static_cast<int32_t>(g_status.master_volume_pct) * 12000) / 100);
    auto* samples = reinterpret_cast<int16_t*>(g_pcm_buf);
    for (uint32_t i = 0; i < kFrames; ++i) {
        const int16_t v = ((i / half_period) & 1u) ? amp : static_cast<int16_t>(-amp);
        samples[i * 2 + 0] = v;
        samples[i * 2 + 1] = v;
    }

    g_bdl[0] = {reinterpret_cast<uint64_t>(g_pcm_buf), 4096u, 0u};

    const uint32_t sd0 = 0x80u + static_cast<uint32_t>(g_status.iss_count) * 0x20u;
    // Reset output stream SD0
    mmio_write8(g_status.mmio_base, sd0 + 0x00u, 0x01u);
    for (uint32_t i = 0; i < 10000u; ++i) {
        if ((mmio_read8(g_status.mmio_base, sd0 + 0x00u) & 0x01u) != 0) break;
    }
    mmio_write8(g_status.mmio_base, sd0 + 0x00u, 0x00u);

    const uint64_t bdl_phys = reinterpret_cast<uint64_t>(g_bdl);
    mmio_write32(g_status.mmio_base, sd0 + 0x18u, static_cast<uint32_t>(bdl_phys));
    mmio_write32(g_status.mmio_base, sd0 + 0x1Cu, static_cast<uint32_t>(bdl_phys >> 32));
    mmio_write32(g_status.mmio_base, sd0 + 0x08u, 4096u); // CBL
    mmio_write16(g_status.mmio_base, sd0 + 0x0Cu, 0u);    // LVI (1 BDL entry - 1)
    mmio_write16(g_status.mmio_base, sd0 + 0x12u, 0x0011u); // 48 kHz 16-bit 2ch

    // Stream ID 1, RUN=1
    mmio_write32(g_status.mmio_base, sd0 + 0x00u, (1u << 20) | 0x02u);

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < milliseconds) {
        asm volatile("hlt");
    }

    mmio_write8(g_status.mmio_base, sd0 + 0x00u, 0x00u); // Stop stream
    return true;
}

bool play_pcm_buffer(const int16_t* stereo_pcm, size_t frames) {
    if (!stereo_pcm || frames == 0 || !g_status.present || !g_status.controller_ready ||
        !g_status.pcm_dma_ready || g_status.speaker_muted) {
        return false;
    }
    const size_t copy_frames = (frames > 1024u) ? 1024u : frames;
    auto* dst = reinterpret_cast<int16_t*>(g_pcm_buf);
    for (size_t i = 0; i < copy_frames * 2u; ++i) {
        dst[i] = static_cast<int16_t>((static_cast<int32_t>(stereo_pcm[i]) * g_status.master_volume_pct) / 100);
    }
    g_bdl[0] = {reinterpret_cast<uint64_t>(g_pcm_buf), static_cast<uint32_t>(copy_frames * 4u), 0u};
    const uint32_t sd0 = 0x80u + static_cast<uint32_t>(g_status.iss_count) * 0x20u;
    const uint64_t bdl_phys = reinterpret_cast<uint64_t>(g_bdl);
    mmio_write32(g_status.mmio_base, sd0 + 0x18u, static_cast<uint32_t>(bdl_phys));
    mmio_write32(g_status.mmio_base, sd0 + 0x1Cu, static_cast<uint32_t>(bdl_phys >> 32));
    mmio_write32(g_status.mmio_base, sd0 + 0x08u, static_cast<uint32_t>(copy_frames * 4u));
    mmio_write16(g_status.mmio_base, sd0 + 0x0Cu, 0u);
    mmio_write16(g_status.mmio_base, sd0 + 0x12u, 0x0011u);
    mmio_write32(g_status.mmio_base, sd0 + 0x00u, (1u << 20) | 0x02u);
    const uint64_t ms = (copy_frames * 1000u) / 48000u + 1u;
    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < ms) asm volatile("hlt");
    mmio_write8(g_status.mmio_base, sd0 + 0x00u, 0x00u);
    return true;
}

size_t capture_pcm_samples(int16_t* out_samples, size_t max_samples) {
    if (!out_samples || max_samples == 0 || !g_status.present || !g_status.controller_ready ||
        !g_status.capture_dma_ready || g_status.mic_muted) {
        return 0;
    }
    const uint32_t is0 = 0x80u;
    const uint64_t bdl_phys = reinterpret_cast<uint64_t>(g_cap_bdl);
    mmio_write32(g_status.mmio_base, is0 + 0x18u, static_cast<uint32_t>(bdl_phys));
    mmio_write32(g_status.mmio_base, is0 + 0x1Cu, static_cast<uint32_t>(bdl_phys >> 32));
    mmio_write32(g_status.mmio_base, is0 + 0x08u, 4096u);
    mmio_write16(g_status.mmio_base, is0 + 0x0Cu, 0u);
    mmio_write16(g_status.mmio_base, is0 + 0x12u, 0x0011u);
    mmio_write32(g_status.mmio_base, is0 + 0x00u, (2u << 20) | 0x02u);
    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < 10u) asm volatile("hlt");
    mmio_write8(g_status.mmio_base, is0 + 0x00u, 0x00u);

    const auto* cap = reinterpret_cast<const int16_t*>(g_cap_buf);
    const size_t avail = (max_samples < 2048u) ? max_samples : 2048u;
    for (size_t i = 0; i < avail; ++i) out_samples[i] = cap[i];
    return avail;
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
    console_write(g_status.controller_name);
    console_write(" [");
    console_write_hex(g_status.vendor_id);
    console_write(":");
    console_write_hex(g_status.device_id);
    console_write("]  Codec: ");
    console_write(g_status.codec_name);
    console_write(" (0x");
    console_write_hex(g_status.primary_codec_id);
    console_write(")  mic=");
    console_write(g_status.mic_muted ? "MUTED" : "ACTIVE");
    console_write("  vol=");
    console_write_dec(g_status.master_volume_pct);
    console_write_line(g_status.hdmi_audio_present ? "% (+HDMI Audio)" : "%");
}

} // namespace trist::drivers::hda
