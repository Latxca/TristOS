// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/intel_uhd.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::drivers::intel_uhd {
namespace {

// Intel Display Engine MMIO offsets (Gen 7..14 / Iris Xe / Arc)
inline constexpr uint32_t REG_PIPEASRC         = 0x6001Cu;
inline constexpr uint32_t REG_PIPEADSL         = 0x70000u;
inline constexpr uint32_t REG_PIPEACONF        = 0x70008u;
inline constexpr uint32_t REG_DSPSURF_A        = 0x7019Cu;
inline constexpr uint32_t REG_PIPEBCONF        = 0x71008u;
inline constexpr uint32_t REG_DDI_BUF_CTL_A    = 0x64000u;
inline constexpr uint32_t REG_DDI_BUF_CTL_B    = 0x64100u;
inline constexpr uint32_t REG_DDI_BUF_CTL_C    = 0x64200u;
inline constexpr uint32_t REG_SDEISR           = 0xC4000u;
inline constexpr uint32_t REG_BLC_PWM_CTL      = 0xC8254u;

struct IntelGpuEntry {
    uint16_t did;
    GpuGen gen;
    bool discrete;
    uint32_t default_mem_mb;
    const char* name;
};

constexpr IntelGpuEntry kIntelGpuTable[] = {
    // Discrete Intel Arc (Battlemage & Alchemist) and Iris Xe Max (DG1)
    {0xE20Bu, GpuGen::Arc_Battlemage, true, 12288, "Intel Arc B580 (Battlemage)"},
    {0xE20Cu, GpuGen::Arc_Battlemage, true, 10240, "Intel Arc B570 (Battlemage)"},
    {0x56A0u, GpuGen::Arc_Alchemist,  true, 16384, "Intel Arc A770 (Alchemist)"},
    {0x56A1u, GpuGen::Arc_Alchemist,  true,  8192, "Intel Arc A750 (Alchemist)"},
    {0x56A2u, GpuGen::Arc_Alchemist,  true,  8192, "Intel Arc A580 (Alchemist)"},
    {0x56A5u, GpuGen::Arc_Alchemist,  true,  6144, "Intel Arc A380 (Alchemist)"},
    {0x56A6u, GpuGen::Arc_Alchemist,  true,  4096, "Intel Arc A310 (Alchemist)"},
    {0x5690u, GpuGen::Arc_Alchemist,  true, 16384, "Intel Arc A770M Mobile"},
    {0x5691u, GpuGen::Arc_Alchemist,  true,  8192, "Intel Arc A730M Mobile"},
    {0x5693u, GpuGen::Arc_Alchemist,  true,  4096, "Intel Arc A370M Mobile"},
    {0x56B1u, GpuGen::Arc_Alchemist,  true,  6144, "Intel Arc Pro A40/A50"},
    {0x4905u, GpuGen::Arc_DG1,        true,  4096, "Intel Iris Xe MAX (DG1)"},
    {0x4907u, GpuGen::Arc_DG1,        true,  4096, "Intel SG-18M (DG1)"},

    // Modern Integrated Intel Arc / Iris Xe (Meteor Lake, Raptor Lake, Alder Lake, Tiger Lake)
    {0x7D55u, GpuGen::Gen12_IrisXe,   false, 128,  "Intel Arc Graphics (Meteor Lake iGPU)"},
    {0xA780u, GpuGen::Gen12_IrisXe,   false, 64,   "Intel UHD 770 (Raptor Lake iGPU)"},
    {0xA788u, GpuGen::Gen12_IrisXe,   false, 64,   "Intel UHD 730 (Raptor Lake iGPU)"},
    {0xA7A0u, GpuGen::Gen12_IrisXe,   false, 128,  "Intel Iris Xe (Raptor Lake Mobile)"},
    {0x4680u, GpuGen::Gen12_IrisXe,   false, 64,   "Intel UHD 770 (Alder Lake iGPU)"},
    {0x4690u, GpuGen::Gen12_IrisXe,   false, 64,   "Intel UHD 730 (Alder Lake iGPU)"},
    {0x46A6u, GpuGen::Gen12_IrisXe,   false, 128,  "Intel Iris Xe (Alder Lake Mobile)"},
    {0x46A8u, GpuGen::Gen12_IrisXe,   false, 128,  "Intel Iris Xe 80EU (Alder Lake)"},
    {0x9A49u, GpuGen::Gen12_IrisXe,   false, 128,  "Intel Iris Xe (Tiger Lake)"},
    {0x9A78u, GpuGen::Gen12_IrisXe,   false, 64,   "Intel UHD Graphics (Tiger Lake)"},

    // Gen 9 / 9.5 / 11 (Gemini Lake, Coffee Lake, Kaby Lake, Skylake, Ice Lake)
    {0x3185u, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics 600 (Gemini Lake)"},
    {0x3184u, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics 605 (Gemini Lake)"},
    {0x3E92u, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics 630 (Coffee Lake)"},
    {0x3E9Bu, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics 630 Mobile"},
    {0x3EA0u, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics 620 (Whiskey Lake)"},
    {0x9B41u, GpuGen::Gen9_UHD,       false, 64,   "Intel UHD Graphics (Comet Lake)"},
    {0x8A52u, GpuGen::Gen11_Iris,     false, 64,   "Intel Iris Plus (Ice Lake)"},
    {0x5916u, GpuGen::Gen9_UHD,       false, 64,   "Intel HD Graphics 620 (Kaby Lake)"},
    {0x5912u, GpuGen::Gen9_UHD,       false, 64,   "Intel HD Graphics 630 (Kaby Lake)"},
    {0x1916u, GpuGen::Gen9_UHD,       false, 64,   "Intel HD Graphics 520 (Skylake)"},
    {0x1912u, GpuGen::Gen9_UHD,       false, 64,   "Intel HD Graphics 530 (Skylake)"},
    {0x1616u, GpuGen::Gen7_8_HD,      false, 64,   "Intel HD Graphics 5500 (Broadwell)"},
    {0x0412u, GpuGen::Gen7_8_HD,      false, 64,   "Intel HD Graphics 4600 (Haswell)"},
    {0x0A16u, GpuGen::Gen7_8_HD,      false, 64,   "Intel HD Graphics 4400 (Haswell)"},
};

DisplayState g_state{};

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

inline uint32_t mmio_read32(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint32_t*>(base + reg);
}

inline void mmio_write32(uint64_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + reg) = val;
}

uint32_t query_dvmt_stolen_mb() {
    // Host bridge 00:00.0 GGC register (0x50) across Intel Core / Celeron chipsets
    const uint16_t vid = pci::read_config16(0, 0, 0, 0x00u);
    if (vid != 0x8086u) return 64u;
    const uint16_t ggc = pci::read_config16(0, 0, 0, 0x50u);
    const uint32_t gms = (ggc >> 8) & 0xFFu;
    if (gms > 0 && gms <= 16) return gms * 32u;
    if (gms >= 0xF0u && gms <= 0xFEu) return (gms - 0xEFu) * 4u;
    return 64u;
}

} // namespace

bool probe_and_init() {
    g_state = DisplayState{};
    g_state.brightness_pct = 80;

    // 1. Scan all PCI display devices: prefer discrete Intel Arc if present, else Intel iGPU, else generic VGA
    const pci::Device* chosen = nullptr;
    const IntelGpuEntry* matched_entry = nullptr;

    for (size_t i = 0; i < pci::device_count(); ++i) {
        const auto* d = pci::get_device(i);
        if (!d || d->class_code != 0x03u) continue;
        if (d->vendor_id == 0x8086u) {
            const IntelGpuEntry* e_hit = nullptr;
            for (const auto& entry : kIntelGpuTable) {
                if (entry.did == d->device_id) { e_hit = &entry; break; }
            }
            if (chosen == nullptr || (e_hit && e_hit->discrete && !(matched_entry && matched_entry->discrete))) {
                chosen = d;
                matched_entry = e_hit;
            }
        }
    }
    if (!chosen) chosen = pci::find_by_class(0x03u, 0x00u);
    if (!chosen) chosen = pci::find_by_class(0x03u, 0x80u);
    if (!chosen) {
        // Generic UEFI GOP / VGA fallback even when PCI class 0x03 is unenumerated
        if (fb_console::is_active()) {
            g_state.present = true;
            g_state.generation = GpuGen::Generic;
            cstr_copy(g_state.model_name, sizeof(g_state.model_name), "Generic UEFI GOP / VESA Display");
            g_state.panel_width = fb_console::width_px();
            g_state.panel_height = fb_console::height_px();
            g_state.stolen_mem_mb = 64u;
            g_state.pipe_a_active = true;
            return true;
        }
        return false;
    }

    pci::enable_bus_mastering(*chosen);
    const uint64_t mmio = pci::bar_address(*chosen, 0);

    g_state.present = true;
    g_state.vendor_id = chosen->vendor_id;
    g_state.device_id = chosen->device_id;
    g_state.mmio_base = mmio;

    if (matched_entry != nullptr) {
        g_state.generation = matched_entry->gen;
        g_state.is_discrete_gpu = matched_entry->discrete;
        cstr_copy(g_state.model_name, sizeof(g_state.model_name), matched_entry->name);
        if (matched_entry->discrete) {
            g_state.lmem_bar_base = pci::bar_address(*chosen, 2);
            g_state.stolen_mem_mb = matched_entry->default_mem_mb;
        } else {
            g_state.stolen_mem_mb = query_dvmt_stolen_mb();
        }
    } else if (chosen->vendor_id == 0x8086u) {
        g_state.generation = GpuGen::Gen9_UHD;
        cstr_copy(g_state.model_name, sizeof(g_state.model_name), "Intel Graphics Controller (8086)");
        g_state.stolen_mem_mb = query_dvmt_stolen_mb();
    } else {
        g_state.generation = GpuGen::Generic;
        cstr_copy(g_state.model_name, sizeof(g_state.model_name), "Generic VESA / GOP Display");
        g_state.stolen_mem_mb = 64u;
    }

    g_state.panel_width = fb_console::width_px();
    g_state.panel_height = fb_console::height_px();

    if (chosen->vendor_id == 0x8086u && mmio != 0) {
        g_state.pipe_a_active = ((mmio_read32(mmio, REG_PIPEACONF) & (1u << 31)) != 0);
        g_state.pipe_b_active = ((mmio_read32(mmio, REG_PIPEBCONF) & (1u << 31)) != 0);

        const uint32_t src = mmio_read32(mmio, REG_PIPEASRC);
        const uint32_t hw_w = ((src >> 16) & 0x1FFFu) + 1u;
        const uint32_t hw_h = (src & 0x0FFFu) + 1u;
        if (hw_w >= 640u && hw_w <= 7680u && hw_h >= 480u && hw_h <= 4320u) {
            if (g_state.panel_width == 0) g_state.panel_width = hw_w;
            if (g_state.panel_height == 0) g_state.panel_height = hw_h;
        }

        const uint32_t ddi_a = mmio_read32(mmio, REG_DDI_BUF_CTL_A);
        const uint32_t ddi_b = mmio_read32(mmio, REG_DDI_BUF_CTL_B);
        const uint32_t ddi_c = mmio_read32(mmio, REG_DDI_BUF_CTL_C);
        const uint32_t hpd = mmio_read32(mmio, REG_SDEISR);
        g_state.hdmi_connected = ((ddi_b & (1u << 31)) != 0) ||
                                 ((ddi_c & (1u << 31)) != 0) ||
                                 ((hpd & ((1u << 21) | (1u << 22))) != 0);
        (void)ddi_a;

        const uint32_t blc = mmio_read32(mmio, REG_BLC_PWM_CTL);
        const uint32_t period = (blc >> 16) & 0xFFFFu;
        const uint32_t duty = blc & 0xFFFFu;
        if (period > 0 && duty <= period) {
            g_state.brightness_pct = static_cast<uint8_t>((duty * 100u) / period);
        }
    }

    if (g_state.panel_width == 0) { g_state.panel_width = 1366; g_state.panel_height = 768; }
    return true;
}

const DisplayState& state() { return g_state; }

bool set_brightness(uint8_t percent) {
    if (percent < 10u) percent = 10u;
    if (percent > 100u) percent = 100u;
    g_state.brightness_pct = percent;

    if (!g_state.present || g_state.vendor_id != 0x8086u || g_state.mmio_base == 0 || g_state.is_discrete_gpu) {
        return false;
    }
    const uint32_t cur = mmio_read32(g_state.mmio_base, REG_BLC_PWM_CTL);
    const uint32_t period = (cur >> 16) & 0xFFFFu;
    if (period == 0) return false;
    const uint32_t duty = (period * percent) / 100u;
    mmio_write32(g_state.mmio_base, REG_BLC_PWM_CTL, (period << 16) | (duty & 0xFFFFu));
    return true;
}

bool flip_primary_surface(uint64_t phys_addr) {
    if (!g_state.present || g_state.vendor_id != 0x8086u || g_state.mmio_base == 0 || phys_addr == 0) {
        return false;
    }
    mmio_write32(g_state.mmio_base, REG_DSPSURF_A, static_cast<uint32_t>(phys_addr & 0xFFFFF000u));
    return true;
}

uint32_t read_pipe_scanline() {
    if (!g_state.present || g_state.vendor_id != 0x8086u || g_state.mmio_base == 0) return 0;
    return mmio_read32(g_state.mmio_base, REG_PIPEADSL) & 0x1FFFu;
}

void show_status() {
    if (!g_state.present) {
        console_write_line("GPU: generic display adapter");
        return;
    }
    console_write("GPU: ");
    console_write(g_state.model_name);
    console_write(" [");
    console_write_hex(g_state.vendor_id);
    console_write(":");
    console_write_hex(g_state.device_id);
    console_write("]  ");
    console_write_dec(g_state.panel_width);
    console_write("x");
    console_write_dec(g_state.panel_height);
    console_write(g_state.is_discrete_gpu ? "  VRAM=" : "  DVMT=");
    console_write_dec(g_state.stolen_mem_mb);
    console_write("MB  backlight=");
    console_write_dec(g_state.brightness_pct);
    console_write("%  HDMI/DP=");
    console_write_line(g_state.hdmi_connected ? "active" : "idle");
}

} // namespace trist::drivers::intel_uhd
