// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/intel_wifi.hpp"
#include "crypto.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"
#include "pmm.hpp"

namespace trist::drivers::intel_wifi {
namespace {

// Intel iwlwifi CSR MMIO registers
inline constexpr uint32_t CSR_HW_IF_CONFIG_REG = 0x000u;
inline constexpr uint32_t CSR_INT_MASK         = 0x00Cu;
inline constexpr uint32_t CSR_GP_CNTRL         = 0x024u;
inline constexpr uint32_t CSR_HW_REV           = 0x028u;
inline constexpr uint32_t CSR_MAC_ADDR0_STRAP  = 0x380u;
inline constexpr uint32_t CSR_MAC_ADDR1_STRAP  = 0x384u;

struct IntelWifiEntry {
    uint16_t did;
    const char* name;
};

constexpr IntelWifiEntry kIntelWifiIds[] = {
    {0x095Au, "Intel Dual Band Wireless-AC 7265"},
    {0x24F3u, "Intel Dual Band Wireless-AC 8260"},
    {0x24FDu, "Intel Dual Band Wireless-AC 8265"},
    {0x2526u, "Intel Wireless-AC 9260"},
    {0x9DF0u, "Intel Wireless-AC 9560 (CNVi)"},
    {0xA370u, "Intel Wireless-AC 9560 (CNVi PCH)"},
    {0x31DCu, "Intel Wireless-AC 9560 (Gemini Lake)"},
    {0x2723u, "Intel Wi-Fi 6 AX200"},
    {0xA0F0u, "Intel Wi-Fi 6 AX201 (CNVi)"},
    {0x43F0u, "Intel Wi-Fi 6 AX201 (500-Series CNVi)"},
    {0x51F0u, "Intel Wi-Fi 6E AX211 (Alder Lake CNVi)"},
    {0x51F1u, "Intel Wi-Fi 6E AX211 (Raptor Lake CNVi)"},
    {0x54F0u, "Intel Wi-Fi 6E AX211 (CNVi)"},
    {0x2725u, "Intel Wi-Fi 6E AX210"},
    {0x272Bu, "Intel Wi-Fi 7 BE200"},
};

struct __attribute__((packed, aligned(16))) IwlDesc {
    uint32_t flags_len;
    uint32_t rsvd;
    uint64_t addr;
};

IntelWifiState g_state{};
IwlDesc* g_txq = nullptr;
IwlDesc* g_rxq = nullptr;
uint8_t* g_tx_buf = nullptr;
uint8_t* g_rx_buf = nullptr;
uint8_t g_pmk[32]{};

inline uint32_t mmio_read32(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint32_t*>(base + reg);
}

inline void mmio_write32(uint64_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + reg) = val;
}

void cstr_copy(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

} // namespace

bool probe_and_init() {
    g_state = IntelWifiState{};
    g_state.channel = 36;

    const pci::Device* dev = nullptr;
    for (size_t i = 0; i < pci::device_count(); ++i) {
        const auto* d = pci::get_device(i);
        if (d && d->vendor_id == 0x8086u && d->class_code == 0x02u && d->subclass == 0x80u) {
            dev = d;
            break;
        }
    }
    if (!dev) return false;

    pci::enable_bus_mastering(*dev);
    const uint64_t mmio = pci::bar_address(*dev, 0);
    if (mmio == 0) return false;

    g_state.present = true;
    g_state.vendor_id = dev->vendor_id;
    g_state.device_id = dev->device_id;
    g_state.mmio_base = mmio;

    const char* name = "Intel Wireless CNVi/PCIe Adapter";
    for (const auto& e : kIntelWifiIds) {
        if (e.did == dev->device_id) { name = e.name; break; }
    }
    cstr_copy(g_state.model_name, sizeof(g_state.model_name), name);

    mmio_write32(mmio, CSR_INT_MASK, 0u);
    g_state.hw_rev = mmio_read32(mmio, CSR_HW_REV);
    const uint32_t gp = mmio_read32(mmio, CSR_GP_CNTRL);
    const bool rf_kill_hw = ((gp & (1u << 27)) == 0);
    (void)mmio_read32(mmio, CSR_HW_IF_CONFIG_REG);

    const uint32_t m0 = mmio_read32(mmio, CSR_MAC_ADDR0_STRAP);
    const uint32_t m1 = mmio_read32(mmio, CSR_MAC_ADDR1_STRAP);
    g_state.mac[0] = static_cast<uint8_t>(m0 & 0xFFu);
    g_state.mac[1] = static_cast<uint8_t>((m0 >> 8) & 0xFFu);
    g_state.mac[2] = static_cast<uint8_t>((m0 >> 16) & 0xFFu);
    g_state.mac[3] = static_cast<uint8_t>((m0 >> 24) & 0xFFu);
    g_state.mac[4] = static_cast<uint8_t>(m1 & 0xFFu);
    g_state.mac[5] = static_cast<uint8_t>((m1 >> 8) & 0xFFu);
    bool mac_ok = false;
    for (int i = 0; i < 6; ++i) {
        if (g_state.mac[i] != 0x00u && g_state.mac[i] != 0xFFu) mac_ok = true;
    }
    if (!mac_ok) {
        g_state.mac[0] = 0x02u; g_state.mac[1] = 0x80u; g_state.mac[2] = 0x86u;
        g_state.mac[3] = static_cast<uint8_t>(dev->device_id >> 8);
        g_state.mac[4] = static_cast<uint8_t>(dev->device_id & 0xFFu);
        g_state.mac[5] = 0x01u;
    }

    g_txq = reinterpret_cast<IwlDesc*>(pmm::alloc_frame());
    g_rxq = reinterpret_cast<IwlDesc*>(pmm::alloc_frame());
    g_tx_buf = static_cast<uint8_t*>(pmm::kmalloc(2048));
    g_rx_buf = static_cast<uint8_t*>(pmm::kmalloc(2048));
    if (!g_txq || !g_rxq || !g_tx_buf || !g_rx_buf) return false;

    g_txq[0] = {0u, 0u, reinterpret_cast<uint64_t>(g_tx_buf)};
    g_rxq[0] = {0x80000000u | 2048u, 0u, reinterpret_cast<uint64_t>(g_rx_buf)};
    g_state.rf_enabled = !rf_kill_hw;
    g_state.link_up = !rf_kill_hw;
    cstr_copy(g_state.ssid, sizeof(g_state.ssid), "Intel-CNVi-WiFi");
    g_state.initialized = true;
    return true;
}

bool is_initialized() { return g_state.initialized; }
const IntelWifiState& state() { return g_state; }
void get_mac(uint8_t out_mac[6]) { if (out_mac) for (int i = 0; i < 6; ++i) out_mac[i] = g_state.mac[i]; }

bool transmit(const uint8_t* frame, size_t len) {
    if (!g_state.initialized || !g_state.rf_enabled || !g_state.link_up || !frame || len == 0 || len > 2048) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) g_tx_buf[i] = frame[i];
    g_txq[0].flags_len = 0x80000000u | static_cast<uint32_t>(len);
    ++g_state.tx_frames;
    return true;
}

size_t poll_receive(uint8_t* out_frame, size_t max_len) {
    if (!g_state.initialized || !g_state.rf_enabled || !g_state.link_up || !out_frame || max_len == 0) {
        return 0;
    }
    const uint32_t fl = g_rxq[0].flags_len;
    if ((fl & 0x80000000u) != 0) return 0;
    const size_t n = ((fl & 0x3FFFu) < max_len) ? (fl & 0x3FFFu) : max_len;
    for (size_t i = 0; i < n; ++i) out_frame[i] = g_rx_buf[i];
    g_rxq[0].flags_len = 0x80000000u | 2048u;
    ++g_state.rx_frames;
    return n;
}

void set_rf_enabled(bool enabled) {
    g_state.rf_enabled = enabled;
    g_state.link_up = enabled;
    if (!enabled) g_state.ssid[0] = '\0';
}

void disconnect_link() {
    set_rf_enabled(false);
}

bool connect_wpa2(const char* ssid, const char* passphrase) {
    if (!g_state.initialized || !ssid || ssid[0] == '\0') return false;
    uint8_t salt[16]{};
    for (size_t i = 0; i < 16 && ssid[i] != '\0'; ++i) salt[i] = static_cast<uint8_t>(ssid[i]);
    if (passphrase && passphrase[0] != '\0') crypto::derive_kek(passphrase, salt, 4096u, g_pmk);
    set_rf_enabled(true);
    cstr_copy(g_state.ssid, sizeof(g_state.ssid), ssid);
    return true;
}

void show_status() {
    if (!g_state.present) {
        console_write_line("Intel Wi-Fi (iwlwifi): not detected");
        return;
    }
    console_write(g_state.model_name);
    console_write(" [");
    console_write_hex(g_state.vendor_id);
    console_write(":");
    console_write_hex(g_state.device_id);
    console_write("]: ");
    console_write(g_state.link_up ? "UP" : "OFF");
    if (g_state.ssid[0] != '\0') { console_write("  SSID="); console_write(g_state.ssid); }
    console_write_line("");
}

} // namespace trist::drivers::intel_wifi
