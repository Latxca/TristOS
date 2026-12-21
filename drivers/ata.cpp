// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "ata.hpp"

namespace trist::drivers::ata {
namespace {

inline constexpr uint16_t kPrimaryBase   = 0x1F0;
inline constexpr uint16_t kPrimaryCtrl   = 0x3F6;
inline constexpr uint16_t kSecondaryBase = 0x170;
inline constexpr uint16_t kSecondaryCtrl = 0x376;

inline constexpr uint8_t kStatusErr  = 1u << 0;
inline constexpr uint8_t kStatusDrq  = 1u << 3;
inline constexpr uint8_t kStatusDf   = 1u << 5;
inline constexpr uint8_t kStatusRdy  = 1u << 6;
inline constexpr uint8_t kStatusBsy  = 1u << 7;

inline constexpr uint8_t kCmdReadSectors  = 0x20;
inline constexpr uint8_t kCmdWriteSectors = 0x30;
inline constexpr uint8_t kCmdCacheFlush   = 0xE7;
inline constexpr uint8_t kCmdIdentify     = 0xEC;

inline uint8_t inb(uint16_t port) {
    uint8_t val;
    asm volatile("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

inline uint16_t inw(uint16_t port) {
    uint16_t val;
    asm volatile("inw %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

inline void outw(uint16_t port, uint16_t val) {
    asm volatile("outw %0, %1" : : "a"(val), "Nd"(port));
}

void io_wait(uint16_t ctrl_port) {
    (void)inb(ctrl_port);
    (void)inb(ctrl_port);
    (void)inb(ctrl_port);
    (void)inb(ctrl_port);
}

bool wait_not_bsy(uint16_t io_base, uint32_t timeout = 200000) {
    for (uint32_t i = 0; i < timeout; ++i) {
        if ((inb(static_cast<uint16_t>(io_base + 7)) & kStatusBsy) == 0) {
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

bool wait_drq_or_err(uint16_t io_base, uint8_t* out_status, uint32_t timeout = 200000) {
    for (uint32_t i = 0; i < timeout; ++i) {
        const uint8_t st = inb(static_cast<uint16_t>(io_base + 7));
        if ((st & kStatusErr) != 0 || (st & kStatusDf) != 0) {
            if (out_status) *out_status = st;
            return false;
        }
        if ((st & kStatusBsy) == 0 && (st & kStatusDrq) != 0) {
            if (out_status) *out_status = st;
            return true;
        }
        asm volatile("pause");
    }
    return false;
}

void copy_name(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

class AtaPioDevice final : public trist::storage::BlockDevice {
public:
    void configure(uint16_t io_base, uint16_t ctrl_port, uint8_t slave, uint64_t sectors, const char* name) {
        io_base_ = io_base;
        ctrl_port_ = ctrl_port;
        slave_ = slave;
        info_.device_id = 0;
        info_.kind = trist::storage::DeviceKind::AtaPio;
        info_.flags = trist::storage::DeviceFlags::FlushRequired;
        info_.block_size = trist::storage::kDefaultSectorSize;
        info_.block_count = sectors;
        copy_name(info_.name, sizeof(info_.name), name);
        present_ = true;
    }

    bool present() const { return present_; }

    const trist::storage::DeviceInfo& info() const override {
        return info_;
    }

    trist::storage::Status read_blocks(uint64_t lba, uint32_t count, void* out_buf) override {
        if (!present_ || out_buf == nullptr) return trist::storage::Status::InvalidArg;
        if (count == 0) return trist::storage::Status::Ok;
        if (lba >= info_.block_count || count > info_.block_count - lba) return trist::storage::Status::OutOfRange;
        if (lba > 0x0FFFFFFFULL) return trist::storage::Status::Unsupported;

        auto* dst = static_cast<uint16_t*>(out_buf);
        uint32_t remaining = count;
        uint64_t cur_lba = lba;

        while (remaining > 0) {
            const uint32_t batch = (remaining > 255) ? 255 : remaining;
            if (!wait_not_bsy(io_base_)) return trist::storage::Status::IoError;

            outb(static_cast<uint16_t>(io_base_ + 6),
                 static_cast<uint8_t>(0xE0u | ((slave_ & 1u) << 4) | ((cur_lba >> 24) & 0x0Fu)));
            io_wait(ctrl_port_);
            outb(static_cast<uint16_t>(io_base_ + 2), static_cast<uint8_t>(batch & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 3), static_cast<uint8_t>(cur_lba & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 4), static_cast<uint8_t>((cur_lba >> 8) & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 5), static_cast<uint8_t>((cur_lba >> 16) & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 7), kCmdReadSectors);

            for (uint32_t s = 0; s < batch; ++s) {
                io_wait(ctrl_port_);
                uint8_t st = 0;
                if (!wait_drq_or_err(io_base_, &st)) {
                    return trist::storage::Status::IoError;
                }
                for (size_t w = 0; w < 256; ++w) {
                    dst[w] = inw(io_base_);
                }
                dst += 256;
            }
            cur_lba += batch;
            remaining -= batch;
        }
        return trist::storage::Status::Ok;
    }

    trist::storage::Status write_blocks(uint64_t lba, uint32_t count, const void* in_buf) override {
        if (!present_ || in_buf == nullptr) return trist::storage::Status::InvalidArg;
        if (count == 0) return trist::storage::Status::Ok;
        if (lba >= info_.block_count || count > info_.block_count - lba) return trist::storage::Status::OutOfRange;
        if (lba > 0x0FFFFFFFULL) return trist::storage::Status::Unsupported;

        const auto* src = static_cast<const uint16_t*>(in_buf);
        uint32_t remaining = count;
        uint64_t cur_lba = lba;

        while (remaining > 0) {
            const uint32_t batch = (remaining > 255) ? 255 : remaining;
            if (!wait_not_bsy(io_base_)) return trist::storage::Status::IoError;

            outb(static_cast<uint16_t>(io_base_ + 6),
                 static_cast<uint8_t>(0xE0u | ((slave_ & 1u) << 4) | ((cur_lba >> 24) & 0x0Fu)));
            io_wait(ctrl_port_);
            outb(static_cast<uint16_t>(io_base_ + 2), static_cast<uint8_t>(batch & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 3), static_cast<uint8_t>(cur_lba & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 4), static_cast<uint8_t>((cur_lba >> 8) & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 5), static_cast<uint8_t>((cur_lba >> 16) & 0xFFu));
            outb(static_cast<uint16_t>(io_base_ + 7), kCmdWriteSectors);

            for (uint32_t s = 0; s < batch; ++s) {
                io_wait(ctrl_port_);
                uint8_t st = 0;
                if (!wait_drq_or_err(io_base_, &st)) {
                    return trist::storage::Status::IoError;
                }
                for (size_t w = 0; w < 256; ++w) {
                    outw(io_base_, src[w]);
                }
                src += 256;
            }
            cur_lba += batch;
            remaining -= batch;
        }
        return flush();
    }

    trist::storage::Status flush() override {
        if (!present_) return trist::storage::Status::NotReady;
        if (!wait_not_bsy(io_base_)) return trist::storage::Status::IoError;
        outb(static_cast<uint16_t>(io_base_ + 6), static_cast<uint8_t>(0xE0u | ((slave_ & 1u) << 4)));
        outb(static_cast<uint16_t>(io_base_ + 7), kCmdCacheFlush);
        return wait_not_bsy(io_base_) ? trist::storage::Status::Ok : trist::storage::Status::IoError;
    }

private:
    trist::storage::DeviceInfo info_{};
    uint16_t io_base_ = 0;
    uint16_t ctrl_port_ = 0;
    uint8_t slave_ = 0;
    bool present_ = false;
};

AtaPioDevice g_ata_slots[4]{};
size_t g_detected_count = 0;

bool identify_drive(uint16_t io_base, uint16_t ctrl_port, uint8_t slave, uint64_t* out_sectors) {
    // Check floating bus
    if (inb(static_cast<uint16_t>(io_base + 7)) == 0xFFu) {
        return false;
    }

    outb(static_cast<uint16_t>(io_base + 6), static_cast<uint8_t>(0xA0u | ((slave & 1u) << 4)));
    io_wait(ctrl_port);
    outb(static_cast<uint16_t>(io_base + 2), 0);
    outb(static_cast<uint16_t>(io_base + 3), 0);
    outb(static_cast<uint16_t>(io_base + 4), 0);
    outb(static_cast<uint16_t>(io_base + 5), 0);
    outb(static_cast<uint16_t>(io_base + 7), kCmdIdentify);

    const uint8_t st = inb(static_cast<uint16_t>(io_base + 7));
    if (st == 0) return false;

    if (!wait_not_bsy(io_base, 100000)) return false;

    // Non-zero LBA mid/high indicates ATAPI/SATA, not standard ATA PIO HDD
    const uint8_t mid = inb(static_cast<uint16_t>(io_base + 4));
    const uint8_t hi  = inb(static_cast<uint16_t>(io_base + 5));
    if (mid != 0 || hi != 0) return false;

    uint8_t drq_st = 0;
    if (!wait_drq_or_err(io_base, &drq_st, 100000)) return false;

    uint16_t ident[256]{};
    for (size_t i = 0; i < 256; ++i) {
        ident[i] = inw(io_base);
    }

    uint64_t sectors = static_cast<uint32_t>(ident[60]) |
                       (static_cast<uint32_t>(ident[61]) << 16);
    if (sectors == 0) {
        // 48-bit LBA words 100..103 fallback
        sectors = static_cast<uint64_t>(ident[100]) |
                  (static_cast<uint64_t>(ident[101]) << 16);
    }
    if (sectors == 0) return false;

    *out_sectors = sectors;
    return true;
}

} // namespace

size_t probe_and_register() {
    g_detected_count = 0;
    struct Target { uint16_t io; uint16_t ctrl; uint8_t slave; const char* name; };
    static constexpr Target kTargets[4] = {
        {kPrimaryBase,   kPrimaryCtrl,   0, "ata0-master"},
        {kPrimaryBase,   kPrimaryCtrl,   1, "ata0-slave"},
        {kSecondaryBase, kSecondaryCtrl, 0, "ata1-master"},
        {kSecondaryBase, kSecondaryCtrl, 1, "ata1-slave"}
    };

    for (size_t i = 0; i < 4; ++i) {
        uint64_t sectors = 0;
        if (identify_drive(kTargets[i].io, kTargets[i].ctrl, kTargets[i].slave, &sectors)) {
            g_ata_slots[g_detected_count].configure(
                kTargets[i].io, kTargets[i].ctrl, kTargets[i].slave, sectors, kTargets[i].name
            );
            (void)trist::storage::register_device(&g_ata_slots[g_detected_count], nullptr);
            ++g_detected_count;
        }
    }
    return g_detected_count;
}

trist::storage::BlockDevice* primary_disk() {
    return (g_detected_count > 0 && g_ata_slots[0].present()) ? &g_ata_slots[0] : nullptr;
}

} // namespace trist::drivers::ata
