// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "drivers/sdhci.hpp"
#include "drivers/pci.hpp"

namespace trist::drivers::sdhci {
namespace {

inline constexpr size_t kMaxSdhciControllers = 4;

// SDHCI register offsets
inline constexpr uint32_t REG_BLOCK_SIZE     = 0x04;
inline constexpr uint32_t REG_BLOCK_COUNT    = 0x06;
inline constexpr uint32_t REG_ARGUMENT       = 0x08;
inline constexpr uint32_t REG_XFER_MODE      = 0x0C;
inline constexpr uint32_t REG_COMMAND        = 0x0E;
inline constexpr uint32_t REG_RESP0          = 0x10;
inline constexpr uint32_t REG_RESP1          = 0x14;
inline constexpr uint32_t REG_RESP2          = 0x18;
inline constexpr uint32_t REG_RESP3          = 0x1C;
inline constexpr uint32_t REG_DATA_PORT      = 0x20;
inline constexpr uint32_t REG_PRESENT_STATE  = 0x24;
inline constexpr uint32_t REG_HOST_CTRL1     = 0x28;
inline constexpr uint32_t REG_PWR_CTRL       = 0x29;
inline constexpr uint32_t REG_CLK_CTRL       = 0x2C;
inline constexpr uint32_t REG_TIMEOUT_CTRL   = 0x2E;
inline constexpr uint32_t REG_SW_RESET       = 0x2F;
inline constexpr uint32_t REG_INT_STATUS     = 0x30;
inline constexpr uint32_t REG_ERR_STATUS     = 0x32;
inline constexpr uint32_t REG_INT_ENABLE     = 0x34;
inline constexpr uint32_t REG_ERR_ENABLE     = 0x36;
inline constexpr uint32_t REG_CAPABILITIES   = 0x40;

// SD/eMMC Command response flags (encoded into bits 0..5 of REG_COMMAND)
inline constexpr uint16_t CMD_RESP_NONE      = 0x00u;
inline constexpr uint16_t CMD_RESP_136       = 0x01u;
inline constexpr uint16_t CMD_RESP_48        = 0x02u;
inline constexpr uint16_t CMD_RESP_48_BUSY   = 0x03u;
inline constexpr uint16_t CMD_CRC_CHECK      = 0x08u;
inline constexpr uint16_t CMD_INDEX_CHECK    = 0x10u;
inline constexpr uint16_t CMD_DATA_PRESENT   = 0x20u;

void io_delay() {
    asm volatile("pause");
}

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

void copy_name(char* dst, size_t cap, const char* prefix, uint32_t index) {
    size_t p = 0;
    while (p + 2 < cap && prefix[p] != '\0') { dst[p] = prefix[p]; ++p; }
    dst[p++] = static_cast<char>('0' + (index % 10));
    dst[p] = '\0';
}

bool wait_cmd_ready(uint64_t base, bool need_dat) {
    const uint32_t mask = need_dat ? 0x03u : 0x01u;
    for (uint32_t i = 0; i < 200000u; ++i) {
        if ((mmio_read32(base, REG_PRESENT_STATE) & mask) == 0) return true;
        io_delay();
    }
    return false;
}

bool send_command(uint64_t base, uint8_t idx, uint32_t arg, uint16_t flags, uint32_t* out_resp0 = nullptr) {
    if (!wait_cmd_ready(base, (flags & CMD_DATA_PRESENT) != 0)) {
        return false;
    }
    mmio_write16(base, REG_INT_STATUS, 0xFFFFu);
    mmio_write16(base, REG_ERR_STATUS, 0xFFFFu);
    mmio_write32(base, REG_ARGUMENT, arg);
    const uint16_t cmd = static_cast<uint16_t>((static_cast<uint16_t>(idx) << 8) | (flags & 0x3Fu));
    mmio_write16(base, REG_COMMAND, cmd);

    for (uint32_t i = 0; i < 400000u; ++i) {
        const uint16_t st = mmio_read16(base, REG_INT_STATUS);
        if (st & 0x8000u) { // ERR_INT
            mmio_write16(base, REG_ERR_STATUS, 0xFFFFu);
            mmio_write16(base, REG_INT_STATUS, 0xFFFFu);
            mmio_write8(base, REG_SW_RESET, 0x06u); // Reset CMD + DAT
            return false;
        }
        if (st & 0x0001u) { // CMD_COMPLETE
            mmio_write16(base, REG_INT_STATUS, 0x0001u);
            if (out_resp0) *out_resp0 = mmio_read32(base, REG_RESP0);
            return true;
        }
        io_delay();
    }
    return false;
}

bool init_host(uint64_t base, bool prefer_1v8) {
    mmio_write8(base, REG_SW_RESET, 0x01u); // Reset All
    for (uint32_t i = 0; i < 100000u; ++i) {
        if ((mmio_read8(base, REG_SW_RESET) & 0x01u) == 0) break;
        io_delay();
    }

    mmio_write16(base, REG_INT_ENABLE, 0xFFFFu);
    mmio_write16(base, REG_ERR_ENABLE, 0xFFFFu);
    mmio_write8(base, REG_TIMEOUT_CTRL, 0x0Eu);

    const uint32_t caps = mmio_read32(base, REG_CAPABILITIES);
    uint8_t pwr = 0x0Fu; // 3.3V + Bus Power On
    if (prefer_1v8 && (caps & (1u << 26)) != 0) {
        pwr = 0x0Bu; // 1.8V + Bus Power On
    } else if ((caps & (1u << 24)) == 0 && (caps & (1u << 25)) != 0) {
        pwr = 0x0Du; // 3.0V
    }
    mmio_write8(base, REG_PWR_CTRL, pwr);

    // Slow clock (~400 kHz) for card identification
    mmio_write16(base, REG_CLK_CTRL, 0x8001u); // Div=0x80 (1/256), IntClkEn=1
    for (uint32_t i = 0; i < 100000u; ++i) {
        if (mmio_read16(base, REG_CLK_CTRL) & 0x0002u) break; // IntClkStable
        io_delay();
    }
    mmio_write16(base, REG_CLK_CTRL, 0x8005u); // + SDClkEn
    return true;
}

class SdhciBlockDevice final : public trist::storage::BlockDevice {
public:
    bool configure(uint64_t mmio_base, bool is_emmc, uint64_t sectors, bool high_cap, uint32_t index) {
        mmio_base_ = mmio_base;
        is_emmc_ = is_emmc;
        high_capacity_ = high_cap;

        info_ = trist::storage::DeviceInfo{};
        copy_name(info_.name, sizeof(info_.name), is_emmc ? "emmc" : "sd", index);
        info_.kind = is_emmc ? trist::storage::DeviceKind::Emmc : trist::storage::DeviceKind::SdCard;
        info_.flags = is_emmc
                          ? trist::storage::DeviceFlags::FlushRequired
                          : (trist::storage::DeviceFlags::Removable | trist::storage::DeviceFlags::FlushRequired);
        info_.block_size = 512;
        info_.block_count = sectors;
        return mmio_base_ != 0 && sectors > 0;
    }

    const trist::storage::DeviceInfo& info() const override { return info_; }

    trist::storage::Status read_blocks(uint64_t lba, uint32_t count, void* out_buf) override {
        if (!out_buf || mmio_base_ == 0) return trist::storage::Status::InvalidArg;
        if (count == 0) return trist::storage::Status::Ok;
        if (lba >= info_.block_count || count > info_.block_count - lba) {
            return trist::storage::Status::OutOfRange;
        }

        auto* dst32 = static_cast<uint32_t*>(out_buf);
        for (uint32_t b = 0; b < count; ++b) {
            const uint64_t cur_lba = lba + b;
            const uint32_t addr = high_capacity_ ? static_cast<uint32_t>(cur_lba)
                                                 : static_cast<uint32_t>(cur_lba * 512ULL);

            mmio_write16(mmio_base_, REG_BLOCK_SIZE, 512u);
            mmio_write16(mmio_base_, REG_BLOCK_COUNT, 1u);
            mmio_write16(mmio_base_, REG_XFER_MODE, 0x0010u); // Data Read, Single Block

            if (!send_command(mmio_base_, 17u, addr,
                              CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK | CMD_DATA_PRESENT)) {
                return trist::storage::Status::IoError;
            }

            if (!wait_buf_ready(true)) return trist::storage::Status::IoError;
            for (uint32_t w = 0; w < 128u; ++w) {
                dst32[b * 128u + w] = mmio_read32(mmio_base_, REG_DATA_PORT);
            }
            if (!wait_xfer_complete()) return trist::storage::Status::IoError;
        }
        return trist::storage::Status::Ok;
    }

    trist::storage::Status write_blocks(uint64_t lba, uint32_t count, const void* in_buf) override {
        if (!in_buf || mmio_base_ == 0) return trist::storage::Status::InvalidArg;
        if (info_.is_read_only()) return trist::storage::Status::ReadOnly;
        if (count == 0) return trist::storage::Status::Ok;
        if (lba >= info_.block_count || count > info_.block_count - lba) {
            return trist::storage::Status::OutOfRange;
        }

        const auto* src32 = static_cast<const uint32_t*>(in_buf);
        for (uint32_t b = 0; b < count; ++b) {
            const uint64_t cur_lba = lba + b;
            const uint32_t addr = high_capacity_ ? static_cast<uint32_t>(cur_lba)
                                                 : static_cast<uint32_t>(cur_lba * 512ULL);

            mmio_write16(mmio_base_, REG_BLOCK_SIZE, 512u);
            mmio_write16(mmio_base_, REG_BLOCK_COUNT, 1u);
            mmio_write16(mmio_base_, REG_XFER_MODE, 0x0000u); // Data Write, Single Block

            if (!send_command(mmio_base_, 24u, addr,
                              CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK | CMD_DATA_PRESENT)) {
                return trist::storage::Status::IoError;
            }

            if (!wait_buf_ready(false)) return trist::storage::Status::IoError;
            for (uint32_t w = 0; w < 128u; ++w) {
                mmio_write32(mmio_base_, REG_DATA_PORT, src32[b * 128u + w]);
            }
            if (!wait_xfer_complete()) return trist::storage::Status::IoError;
        }
        return trist::storage::Status::Ok;
    }

    trist::storage::Status flush() override {
        if (mmio_base_ == 0) return trist::storage::Status::NotReady;
        return trist::storage::Status::Ok;
    }

private:
    bool wait_buf_ready(bool for_read) const {
        const uint16_t mask = for_read ? 0x0020u : 0x0010u; // BUF_READ_RDY / BUF_WRITE_RDY
        for (uint32_t i = 0; i < 400000u; ++i) {
            const uint16_t st = mmio_read16(mmio_base_, REG_INT_STATUS);
            if (st & 0x8000u) return false;
            if (st & mask) {
                mmio_write16(mmio_base_, REG_INT_STATUS, mask);
                return true;
            }
            io_delay();
        }
        return false;
    }

    bool wait_xfer_complete() const {
        for (uint32_t i = 0; i < 400000u; ++i) {
            const uint16_t st = mmio_read16(mmio_base_, REG_INT_STATUS);
            if (st & 0x8000u) return false;
            if (st & 0x0002u) {
                mmio_write16(mmio_base_, REG_INT_STATUS, 0x0002u);
                return true;
            }
            io_delay();
        }
        return false;
    }

    trist::storage::DeviceInfo info_{};
    uint64_t mmio_base_ = 0;
    bool is_emmc_ = false;
    bool high_capacity_ = true;
};

ControllerInfo g_controllers[kMaxSdhciControllers]{};
SdhciBlockDevice g_devices[kMaxSdhciControllers]{};
size_t g_controller_count = 0;
SdhciBlockDevice* g_primary_emmc = nullptr;
SdhciBlockDevice* g_primary_sd = nullptr;

bool bringup_emmc(uint64_t base, ControllerInfo& ctrl) {
    init_host(base, true);
    if (!send_command(base, 0u, 0u, CMD_RESP_NONE)) return false;

    uint32_t ocr = 0;
    bool ready = false;
    for (uint32_t tries = 0; tries < 256u; ++tries) {
        if (send_command(base, 1u, 0x40FF8080u, CMD_RESP_48, &ocr)) {
            if ((ocr & (1u << 31)) != 0) {
                ready = true;
                break;
            }
        }
    }
    if (!ready) return false;

    ctrl.high_capacity = (ocr & (1u << 30)) != 0;
    if (!send_command(base, 2u, 0u, CMD_RESP_136)) return false;
    if (!send_command(base, 3u, 0x00010000u, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK)) return false;
    if (!send_command(base, 7u, 0x00010000u, CMD_RESP_48_BUSY | CMD_CRC_CHECK | CMD_INDEX_CHECK)) return false;

    // Raise SD clock divider (bits [15:8] = 0x02 -> /4, high-speed eMMC clock)
    mmio_write16(base, REG_CLK_CTRL, 0x0205u);
    mmio_write8(base, REG_HOST_CTRL1, 0x02u); // 4-bit bus width optional default keep safe

    // Query EXT_CSD (CMD8) to extract exact eMMC SEC_COUNT (bytes 212..215)
    mmio_write16(base, REG_BLOCK_SIZE, 512u);
    mmio_write16(base, REG_BLOCK_COUNT, 1u);
    mmio_write16(base, REG_XFER_MODE, 0x0010u);
    uint64_t sectors = 0;
    if (send_command(base, 8u, 0u, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK | CMD_DATA_PRESENT)) {
        uint8_t ext_csd[512]{};
        bool ok = false;
        for (uint32_t i = 0; i < 200000u; ++i) {
            if (mmio_read16(base, REG_INT_STATUS) & 0x0020u) {
                ok = true;
                break;
            }
            io_delay();
        }
        if (ok) {
            auto* words = reinterpret_cast<uint32_t*>(ext_csd);
            for (uint32_t w = 0; w < 128u; ++w) words[w] = mmio_read32(base, REG_DATA_PORT);
            const uint32_t sec_count =
                static_cast<uint32_t>(ext_csd[212]) |
                (static_cast<uint32_t>(ext_csd[213]) << 8) |
                (static_cast<uint32_t>(ext_csd[214]) << 16) |
                (static_cast<uint32_t>(ext_csd[215]) << 24);
            sectors = sec_count;
        }
    }
    if (sectors == 0) {
        // Fallback 32 GB nominal eMMC geometry if EXT_CSD unavailable
        sectors = 61071360ULL;
    }

    ctrl.total_sectors = sectors;
    ctrl.card_inserted = true;
    ctrl.initialized = true;
    return true;
}

bool bringup_sd(uint64_t base, ControllerInfo& ctrl) {
    init_host(base, false);
    const uint32_t pstate = mmio_read32(base, REG_PRESENT_STATE);
    ctrl.card_inserted = (pstate & (1u << 16)) != 0;
    if (!ctrl.card_inserted) return false;

    if (!send_command(base, 0u, 0u, CMD_RESP_NONE)) return false;
    uint32_t r = 0;
    const bool sdhc = send_command(base, 8u, 0x000001AAu, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK, &r);

    uint32_t ocr = 0;
    bool ready = false;
    for (uint32_t tries = 0; tries < 256u; ++tries) {
        if (!send_command(base, 55u, 0u, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK)) break;
        const uint32_t acmd_arg = sdhc ? 0x40FF8000u : 0x00FF8000u;
        if (send_command(base, 41u, acmd_arg, CMD_RESP_48, &ocr)) {
            if ((ocr & (1u << 31)) != 0) {
                ready = true;
                break;
            }
        }
    }
    if (!ready) return false;
    ctrl.high_capacity = (ocr & (1u << 30)) != 0;

    if (!send_command(base, 2u, 0u, CMD_RESP_136)) return false;
    uint32_t rca_resp = 0;
    if (!send_command(base, 3u, 0u, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK, &rca_resp)) return false;
    const uint32_t rca = rca_resp & 0xFFFF0000u;

    uint64_t sectors = 0;
    if (send_command(base, 9u, rca, CMD_RESP_136)) {
        const uint32_t csd1 = mmio_read32(base, REG_RESP1);
        const uint32_t csd2 = mmio_read32(base, REG_RESP2);
        const uint32_t csd_struct = (mmio_read32(base, REG_RESP3) >> 22) & 0x3u;
        if (csd_struct == 1u) { // CSD v2.0 SDHC/SDXC
            const uint32_t c_size = ((csd2 & 0x3Fu) << 16) | ((csd1 >> 16) & 0xFFFFu);
            sectors = static_cast<uint64_t>(c_size + 1u) * 1024ULL;
        }
    }
    if (sectors == 0) sectors = 2ULL * 1024ULL * 1024ULL;

    if (!send_command(base, 7u, rca, CMD_RESP_48_BUSY | CMD_CRC_CHECK | CMD_INDEX_CHECK)) return false;
    (void)send_command(base, 16u, 512u, CMD_RESP_48 | CMD_CRC_CHECK | CMD_INDEX_CHECK);
    mmio_write16(base, REG_CLK_CTRL, 0x0205u);

    ctrl.total_sectors = sectors;
    ctrl.initialized = true;
    return true;
}

} // namespace

size_t probe_and_register() {
    g_controller_count = 0;
    g_primary_emmc = nullptr;
    g_primary_sd = nullptr;

    size_t registered = 0;
    uint32_t emmc_idx = 0;
    uint32_t sd_idx = 0;

    size_t next_idx = 0;
    while (g_controller_count < kMaxSdhciControllers) {
        const pci::Device* dev = pci::find_by_class_progif(0x08u, 0x05u, 0xFFu, next_idx, &next_idx);
        if (!dev) break;

        pci::enable_bus_mastering(*dev);
        const uint64_t mmio = pci::bar_address(*dev, 0);
        if (mmio == 0) continue;

        const size_t slot = g_controller_count++;
        ControllerInfo& ctrl = g_controllers[slot];
        ctrl = ControllerInfo{};
        ctrl.present = true;
        ctrl.vendor_id = dev->vendor_id;
        ctrl.device_id = dev->device_id;
        ctrl.mmio_base = mmio;
        // Intel Gemini Lake eMMC controller is 8086:31CC; generic eMMC slots if prog_if==0x01 or 31CC
        ctrl.is_emmc = (dev->vendor_id == 0x8086u && dev->device_id == 0x31CCu);

        const bool ok = ctrl.is_emmc ? bringup_emmc(mmio, ctrl) : bringup_sd(mmio, ctrl);
        if (ok) {
            const uint32_t dev_num = ctrl.is_emmc ? emmc_idx++ : sd_idx++;
            if (g_devices[slot].configure(mmio, ctrl.is_emmc, ctrl.total_sectors, ctrl.high_capacity, dev_num)) {
                if (trist::storage::register_device(&g_devices[slot]) == trist::storage::Status::Ok) {
                    if (ctrl.is_emmc && !g_primary_emmc) g_primary_emmc = &g_devices[slot];
                    if (!ctrl.is_emmc && !g_primary_sd) g_primary_sd = &g_devices[slot];
                    ++registered;
                }
            }
        }
    }

    return registered;
}

trist::storage::BlockDevice* primary_emmc() { return g_primary_emmc; }
trist::storage::BlockDevice* primary_sd() { return g_primary_sd; }
size_t controller_count() { return g_controller_count; }
const ControllerInfo* get_controller(size_t index) {
    return (index < g_controller_count) ? &g_controllers[index] : nullptr;
}

} // namespace trist::drivers::sdhci
