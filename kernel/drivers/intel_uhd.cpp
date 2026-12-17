// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/intel_uhd.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"

namespace trist::drivers::intel_uhd {
namespace {

// Intel Gen 9.5 (Gemini Lake UHD Graphics 600) Display Engine MMIO offsets
inline constexpr uint32_t REG_PIPEASRC         = 0x6001Cu;
inline constexpr uint32_t REG_PIPEACONF        = 0x70008u;
inline constexpr uint32_t REG_PIPEADSL         = 0x70000u; // Pipe A scanline counter
inline constexpr uint32_t REG_DSPSURF_A        = 0x7019Cu; // Primary Plane Surface Address
inline constexpr uint32_t REG_DDI_BUF_CTL_B    = 0x64100u; // HDMI-B / DP-B
inline constexpr uint32_t REG_DDI_BUF_CTL_C    = 0x64200u; // HDMI-C
inline constexpr uint32_t REG_SDEISR           = 0xC4000u; // South Display Hotplug ISR
inline constexpr uint32_t REG_BLC_PWM_CTL      = 0xC8254u; // Backlight duty/freq

DisplayState g_state{};

inline uint32_t mmio_read32(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint32_t*>(base + reg);
}

inline void mmio_write32(uint64_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + reg) = val;
}

uint32_t query_dvmt_stolen_mb() {
    const pci::Device* host = pci::find_device(0x8086u, 0x31F0u);
    if (!host) return 64u;
    const uint16_t ggc = pci::read_config16(host->bus, host->slot, host->func, 0x50u);
    const uint32_t gms = (ggc >> 8) & 0xFFu;
    if (gms > 0 && gms <= 16) return gms * 32u;
    return 64u;
}

} // namespace

bool probe_and_init() {
    g_state = DisplayState{};
    g_state.brightness_pct = 80;

    // Look for Intel UHD Graphics 600 (8086:3185 / 8086:3184) or any PCI Display VGA controller
    const pci::Device* dev = pci::find_device(0x8086u, 0x3185u);
    if (!dev) dev = pci::find_device(0x8086u, 0x3184u);
    if (!dev) dev = pci::find_by_class(0x03u, 0x00u);
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);

    g_state.present = true;
    g_state.vendor_id = dev->vendor_id;
    g_state.device_id = dev->device_id;
    g_state.mmio_base = mmio;
    g_state.stolen_mem_mb = query_dvmt_stolen_mb();

    // Start from UEFI GOP resolution if available (e.g. 1366x768 panel)
    g_state.panel_width = fb_console::width_px();
    g_state.panel_height = fb_console::height_px();

    if (dev->vendor_id == 0x8086u && mmio != 0) {
        const uint32_t pipe_conf = mmio_read32(mmio, REG_PIPEACONF);
        g_state.pipe_a_active = ((pipe_conf & (1u << 31)) != 0);

        const uint32_t src = mmio_read32(mmio, REG_PIPEASRC);
        const uint32_t hw_w = ((src >> 16) & 0x1FFFu) + 1u;
        const uint32_t hw_h = (src & 0x0FFFu) + 1u;
        if (hw_w >= 640u && hw_w <= 4096u && hw_h >= 480u && hw_h <= 2160u) {
            if (g_state.panel_width == 0) g_state.panel_width = hw_w;
            if (g_state.panel_height == 0) g_state.panel_height = hw_h;
        }

        const uint32_t ddi_b = mmio_read32(mmio, REG_DDI_BUF_CTL_B);
        const uint32_t ddi_c = mmio_read32(mmio, REG_DDI_BUF_CTL_C);
        const uint32_t hpd = mmio_read32(mmio, REG_SDEISR);
        g_state.hdmi_connected = ((ddi_b & (1u << 31)) != 0) ||
                                 ((ddi_c & (1u << 31)) != 0) ||
                                 ((hpd & ((1u << 21) | (1u << 22))) != 0);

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

const DisplayState& state() {
    return g_state;
}

bool set_brightness(uint8_t percent) {
    if (percent < 10u) percent = 10u;
    if (percent > 100u) percent = 100u;
    g_state.brightness_pct = percent;

    if (!g_state.present || g_state.vendor_id != 0x8086u || g_state.mmio_base == 0) {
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
        console_write_line("Intel UHD 600: generic display adapter");
        return;
    }
    console_write("GPU: PCI ");
    console_write_hex(g_state.vendor_id);
    console_write(":");
    console_write_hex(g_state.device_id);
    console_write("  mode=");
    console_write_dec(g_state.panel_width);
    console_write("x");
    console_write_dec(g_state.panel_height);
    console_write("  shared_mem=");
    console_write_dec(g_state.stolen_mem_mb);
    console_write("MB  backlight=");
    console_write_dec(g_state.brightness_pct);
    console_write("%  HDMI1.4=");
    console_write_line(g_state.hdmi_connected ? "connected" : "idle");
}

} // namespace trist::drivers::intel_uhd
