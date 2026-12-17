// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "../net.hpp"

#include <stddef.h>
#include <stdint.h>

namespace trist::drivers::e1000 {

inline constexpr uint16_t kVendorIntel        = 0x8086u;
inline constexpr uint16_t kDevice82540Em      = 0x100Eu; // Standard QEMU e1000
inline constexpr uint16_t kDevice82545Em      = 0x100Fu;
inline constexpr uint16_t kDevice82574L       = 0x10D3u;
inline constexpr uint16_t kDevice82579Lm      = 0x1502u;
inline constexpr uint16_t kDeviceI211At       = 0x1539u;
inline constexpr uint16_t kDeviceI217Lm       = 0x153Au;
inline constexpr uint16_t kDeviceI217V        = 0x153Bu;
inline constexpr uint16_t kDeviceI218Lm       = 0x155Au;
inline constexpr uint16_t kDeviceI219Lm       = 0x156Fu;
inline constexpr uint16_t kDeviceI219V        = 0x1570u;
inline constexpr uint16_t kDeviceI219Lm5      = 0x15B7u;
inline constexpr uint16_t kDeviceI219Lm7      = 0x15BBu;
inline constexpr uint16_t kDeviceI219V7       = 0x15BCu;
inline constexpr uint16_t kDeviceI219Lm11     = 0x0D4Eu;
inline constexpr uint16_t kDeviceI219Lm17     = 0x1A1Eu;
inline constexpr uint16_t kDeviceI225Lm       = 0x15F2u;
inline constexpr uint16_t kDeviceI225V        = 0x15F3u;
inline constexpr uint16_t kDeviceI226Lm       = 0x125Bu;
inline constexpr uint16_t kDeviceI226V        = 0x125Cu;

const char* model_name(uint16_t device_id);
bool is_supported_intel_nic(uint16_t vendor_id, uint8_t class_code, uint8_t subclass);

inline constexpr size_t kRxRingSize         = 32;
inline constexpr size_t kTxRingSize         = 32;
inline constexpr size_t kRxBufferBytes      = 2048;
inline constexpr size_t kTxBufferBytes      = 2048;

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    AlreadyInitialized,
    NotInitialized,
    IoSpaceUnsupported,
    LinkDown,
    TxTimeout
};

struct Config {
    volatile uint8_t* mmio_base; // Mapped BAR0 virtual base address
    uint64_t hhdm_offset;        // Higher-half direct map offset (0 if identity-mapped)
    trist::net::Ipv4Address ip;
    trist::net::Ipv4Address netmask;
    trist::net::Ipv4Address gateway;
    bool auto_init_net;          // Automatically call trist::net::init() on success
};

Status init(const Config& config);
bool is_initialized();
void poll_link_status();
void disconnect_hardware();
void reconnect_hardware();

trist::net::MacAddress mac_address();
bool link_up();
trist::net::DriverOps driver_ops();

bool transmit_frame(void* ctx, const uint8_t* frame, size_t len);
size_t poll_receive_frame(void* ctx, uint8_t* out_frame, size_t max_len);

const char* status_to_string(Status status);

} // namespace trist::drivers::e1000
