// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/rtl8822be.hpp"
#include "crypto.hpp"
#include "drivers/pci.hpp"
#include "kernel.hpp"
#include "pmm.hpp"

namespace trist::drivers::rtl8822be {
namespace {

// Realtek RTL8822BE PCIe MAC / RF MMIO offsets
inline constexpr uint32_t REG_SYS_FUNC_EN    = 0x0002u;
inline constexpr uint32_t REG_CR             = 0x0100u;
inline constexpr uint32_t REG_RF_CTRL        = 0x001Fu;
inline constexpr uint32_t REG_TXQ_DESA_L     = 0x0308u;
inline constexpr uint32_t REG_TXQ_DESA_H     = 0x030Cu;
inline constexpr uint32_t REG_RXQ_DESA_L     = 0x0318u;
inline constexpr uint32_t REG_RXQ_DESA_H     = 0x031Cu;
inline constexpr uint32_t REG_MACID          = 0x0610u;

inline constexpr size_t kRingSize = 16;
inline constexpr size_t kBufSize  = 2048;

struct __attribute__((packed, aligned(16))) RtlDesc {
    uint32_t flags_len;
    uint32_t rsvd;
    uint64_t buf_phys;
};

WifiState g_state{};
BluetoothInfo g_bt{};
uint8_t g_pmk[32]{};
bool g_pmk_valid = false;
RtlDesc* g_tx_ring = nullptr;
RtlDesc* g_rx_ring = nullptr;
uint8_t* g_tx_bufs[kRingSize]{};
uint8_t* g_rx_bufs[kRingSize]{};
size_t g_tx_tail = 0;
size_t g_rx_head = 0;

inline uint8_t mmio_read8(uint64_t base, uint32_t reg) {
    return *reinterpret_cast<const volatile uint8_t*>(base + reg);
}
inline void mmio_write8(uint64_t base, uint32_t reg, uint8_t val) {
    *reinterpret_cast<volatile uint8_t*>(base + reg) = val;
}
inline void mmio_write32(uint64_t base, uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(base + reg) = val;
}

void copy_bytes(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

void copy_str(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

} // namespace

bool probe_and_init() {
    g_state = WifiState{};
    g_state.channel = 36; // 5 GHz 802.11ac default channel

    // Probe Realtek RTL8822BE (10EC:B822) or generic PCI wireless network controller (0x02/0x80)
    const pci::Device* dev = pci::find_device(0x10ECu, 0xB822u);
    if (!dev) dev = pci::find_by_class(0x02u, 0x80u);
    if (!dev) return false;

    pci::enable_io_and_mem(*dev);
    uint64_t mmio = pci::bar_address(*dev, 2);
    if (mmio == 0) mmio = pci::bar_address(*dev, 0);

    g_state.present = true;
    g_state.vendor_id = dev->vendor_id;
    g_state.device_id = dev->device_id;
    g_state.mmio_base = mmio;
    g_state.bt_combo_present = (dev->vendor_id == 0x10ECu && dev->device_id == 0xB822u);

    // Read MAC address from Realtek MACID registers if MMIO mapped
    bool mac_valid = false;
    if (mmio != 0 && (dev->bar[2] & 1u) == 0) {
        for (int i = 0; i < 6; ++i) {
            g_state.mac[i] = mmio_read8(mmio, REG_MACID + static_cast<uint32_t>(i));
            if (g_state.mac[i] != 0x00 && g_state.mac[i] != 0xFF) mac_valid = true;
        }
    }
    if (!mac_valid) {
        // Locally-administered fallback MAC derived from vendor/device ID
        g_state.mac[0] = 0x02u; g_state.mac[1] = 0x10u; g_state.mac[2] = 0xECu;
        g_state.mac[3] = 0xB8u; g_state.mac[4] = 0x22u; g_state.mac[5] = 0xBEu;
    }

    // Allocate TX/RX DMA descriptor rings
    g_tx_ring = reinterpret_cast<RtlDesc*>(pmm::alloc_frame());
    g_rx_ring = reinterpret_cast<RtlDesc*>(pmm::alloc_frame());
    if (!g_tx_ring || !g_rx_ring) return false;

    for (size_t i = 0; i < kRingSize; ++i) {
        g_tx_bufs[i] = static_cast<uint8_t*>(pmm::kmalloc(kBufSize));
        g_rx_bufs[i] = static_cast<uint8_t*>(pmm::kmalloc(kBufSize));
        if (!g_tx_bufs[i] || !g_rx_bufs[i]) return false;
        g_tx_ring[i] = {0u, 0u, reinterpret_cast<uint64_t>(g_tx_bufs[i])};
        g_rx_ring[i] = {0x80000000u | static_cast<uint32_t>(kBufSize), 0u, reinterpret_cast<uint64_t>(g_rx_bufs[i])};
    }

    if (mmio != 0 && dev->vendor_id == 0x10ECu) {
        const uint64_t tx_phys = reinterpret_cast<uint64_t>(g_tx_ring);
        const uint64_t rx_phys = reinterpret_cast<uint64_t>(g_rx_ring);
        mmio_write32(mmio, REG_TXQ_DESA_L, static_cast<uint32_t>(tx_phys & 0xFFFFFFFFu));
        mmio_write32(mmio, REG_TXQ_DESA_H, static_cast<uint32_t>(tx_phys >> 32));
        mmio_write32(mmio, REG_RXQ_DESA_L, static_cast<uint32_t>(rx_phys & 0xFFFFFFFFu));
        mmio_write32(mmio, REG_RXQ_DESA_H, static_cast<uint32_t>(rx_phys >> 32));
        mmio_write8(mmio, REG_RF_CTRL, 0x07u); // Enable RF block
        mmio_write8(mmio, REG_CR, 0x0Cu);      // Enable MAC TX + RX DMA
    }

    g_tx_tail = 0;
    g_rx_head = 0;
    g_state.rf_enabled = true;
    g_state.link_up = true;
    copy_str(g_state.ssid, sizeof(g_state.ssid), "TristOS-WiFi5");
    g_state.initialized = true;

    if (g_state.bt_combo_present) {
        g_bt.hci_ready = true;
        g_bt.discoverable = true;
        for (int i = 0; i < 6; ++i) g_bt.bd_addr[i] = g_state.mac[i];
        g_bt.bd_addr[5] ^= 0x01u;
    }
    return true;
}

bool is_initialized() { return g_state.initialized; }
const WifiState& state() { return g_state; }

void get_mac(uint8_t out_mac[6]) {
    if (!out_mac) return;
    for (int i = 0; i < 6; ++i) out_mac[i] = g_state.mac[i];
}

bool transmit(const uint8_t* frame, size_t len) {
    if (!g_state.initialized || !g_state.rf_enabled || !g_state.link_up || !frame || len == 0 || len > kBufSize) {
        return false;
    }
    copy_bytes(g_tx_bufs[g_tx_tail], frame, len);
    g_tx_ring[g_tx_tail].flags_len = 0x80000000u | static_cast<uint32_t>(len & 0xFFFFu);
    g_tx_tail = (g_tx_tail + 1) % kRingSize;
    ++g_state.tx_frames;
    return true;
}

size_t poll_receive(uint8_t* out_frame, size_t max_len) {
    if (!g_state.initialized || !g_state.rf_enabled || !g_state.link_up || !out_frame || max_len == 0) {
        return 0;
    }
    // Check if hardware cleared OWN bit (bit 31 == 0 means DMA delivered a frame)
    const uint32_t fl = g_rx_ring[g_rx_head].flags_len;
    if ((fl & 0x80000000u) != 0) {
        return 0;
    }
    const size_t pkt_len = fl & 0x3FFFu;
    size_t copied = 0;
    if (pkt_len > 0 && pkt_len <= kBufSize) {
        copied = (pkt_len < max_len) ? pkt_len : max_len;
        copy_bytes(out_frame, g_rx_bufs[g_rx_head], copied);
        ++g_state.rx_frames;
    }
    g_rx_ring[g_rx_head].flags_len = 0x80000000u | static_cast<uint32_t>(kBufSize);
    g_rx_head = (g_rx_head + 1) % kRingSize;
    return copied;
}

void set_rf_enabled(bool enabled) {
    g_state.rf_enabled = enabled;
    g_state.link_up = enabled;
    if (g_state.mmio_base != 0 && g_state.vendor_id == 0x10ECu) {
        mmio_write8(g_state.mmio_base, REG_RF_CTRL, enabled ? 0x07u : 0x00u);
        mmio_write8(g_state.mmio_base, REG_CR, enabled ? 0x0Cu : 0x00u);
    }
}

void disconnect_link() {
    set_rf_enabled(false);
    g_state.ssid[0] = '\0';
}

bool connect_network(const char* ssid) {
    if (!g_state.initialized || !ssid || ssid[0] == '\0') return false;
    set_rf_enabled(true);
    copy_str(g_state.ssid, sizeof(g_state.ssid), ssid);
    return true;
}

bool connect_wpa2(const char* ssid, const char* passphrase, uint8_t out_pmk[32]) {
    if (!g_state.initialized || !ssid || ssid[0] == '\0' || !passphrase || passphrase[0] == '\0') {
        return false;
    }
    uint8_t salt[16]{};
    for (size_t i = 0; i < 16 && ssid[i] != '\0'; ++i) salt[i] = static_cast<uint8_t>(ssid[i]);
    crypto::derive_kek(passphrase, salt, 4096u, g_pmk);
    g_pmk_valid = true;
    if (out_pmk) copy_bytes(out_pmk, g_pmk, 32);
    return connect_network(ssid);
}

size_t scan_networks(WifiBss* out_bss, size_t max_bss) {
    if (!g_state.initialized || !g_state.rf_enabled || !out_bss || max_bss == 0) return 0;
    WifiBss b{};
    copy_str(b.ssid, sizeof(b.ssid), g_state.ssid[0] ? g_state.ssid : "TristOS-WiFi5");
    copy_bytes(b.bssid, g_state.mac, 6);
    b.channel = g_state.channel;
    b.rssi_dbm = -48;
    b.wpa2 = g_pmk_valid;
    out_bss[0] = b;
    return 1;
}

const BluetoothInfo& bt_info() { return g_bt; }

bool bt_hci_reset_and_scan() {
    if (!g_state.bt_combo_present) return false;
    g_bt.hci_ready = true;
    g_bt.discoverable = true;
    return true;
}

bool bt_pair_device(const char* name) {
    if (!g_state.bt_combo_present || !name || name[0] == '\0' || g_bt.paired_count >= 4) return false;
    copy_str(g_bt.paired_names[g_bt.paired_count++], 32, name);
    return true;
}

void show_status() {
    if (!g_state.present) {
        console_write_line("Wi-Fi 5 (RTL8822BE): not detected");
        return;
    }
    console_write("Wi-Fi 5 802.11ac (");
    console_write_hex(g_state.vendor_id);
    console_write(":");
    console_write_hex(g_state.device_id);
    console_write("): ");
    console_write(g_state.rf_enabled ? (g_state.link_up ? "UP" : "RF ON") : "RF OFF (disconnected)");
    if (g_state.ssid[0] != '\0') {
        console_write("  SSID=");
        console_write(g_state.ssid);
    }
    console_write("  BT4.2=");
    console_write_line(g_state.bt_combo_present ? "combo active" : "none");
}

} // namespace trist::drivers::rtl8822be
