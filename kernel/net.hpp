// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::net {

inline constexpr size_t kMacAddrLen = 6;
inline constexpr size_t kIpv4AddrLen = 4;
inline constexpr size_t kEthernetHeaderLen = 14;
inline constexpr size_t kIpv4MinHeaderLen = 20;
inline constexpr size_t kUdpHeaderLen = 8;
inline constexpr size_t kTcpMinHeaderLen = 20;
inline constexpr size_t kIcmpMinHeaderLen = 8;
inline constexpr size_t kMaxFrameBytes = 1536;
inline constexpr size_t kMaxPacketPool = 32;
inline constexpr size_t kArpTableSize = 16;

inline constexpr uint16_t kEtherTypeIpv4 = 0x0800u;
inline constexpr uint16_t kEtherTypeArp  = 0x0806u;

inline constexpr uint8_t kIpProtoIcmp = 1u;
inline constexpr uint8_t kIpProtoTcp  = 6u;
inline constexpr uint8_t kIpProtoUdp  = 17u;

inline constexpr uint8_t kIcmpEchoReply   = 0u;
inline constexpr uint8_t kIcmpEchoRequest = 8u;

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    NotInitialized,
    NoBuffer,
    LinkDown,
    ArpPending,
    Dropped,
    BufferTooSmall,
    TransmitFailed,
    Timeout
};

struct MacAddress {
    uint8_t bytes[kMacAddrLen];
};

struct Ipv4Address {
    uint8_t bytes[kIpv4AddrLen];
};

struct Packet {
    uint8_t data[kMaxFrameBytes];
    size_t length;
    bool in_use;
};

struct ArpEntry {
    Ipv4Address ip;
    MacAddress mac;
    bool valid;
};

struct NetConfig {
    MacAddress mac;
    Ipv4Address ip;
    Ipv4Address netmask;
    Ipv4Address gateway;
    Ipv4Address dns_server;
    bool link_up;
};

using TransmitFrameFn = bool (*)(void* driver_ctx, const uint8_t* frame, size_t len);
using PollReceiveFn  = size_t (*)(void* driver_ctx, uint8_t* out_frame, size_t max_len);

struct DriverOps {
    void* ctx;
    TransmitFrameFn transmit;
    PollReceiveFn poll_receive;
};

using IcmpEchoCallback = void (*)(void* user_ctx,
                                  Ipv4Address src_ip,
                                  uint16_t identifier,
                                  uint16_t sequence);

using UdpRecvCallback = void (*)(void* user_ctx,
                                 Ipv4Address src_ip,
                                 uint16_t src_port,
                                 uint16_t dst_port,
                                 const uint8_t* payload,
                                 size_t len);

// Initialization, link state, and configuration
Status init(const NetConfig& config, const DriverOps& ops);
bool probe_and_init_e1000();
bool probe_and_init_rtl8822be();
bool probe_and_init_nic();
bool is_initialized();
void set_link_up(bool up);
void set_ip_config(Ipv4Address ip, Ipv4Address netmask, Ipv4Address gateway, Ipv4Address dns);
const NetConfig& config();

// Packet buffer pool helpers
Packet* alloc_packet();
void free_packet(Packet* pkt);
size_t free_packet_count();

// Poll NIC receive queue and process Ethernet / ARP / IPv4 / ICMP / UDP / TCP frames
void poll();

// ARP cache lookup and outbound ARP request
bool arp_lookup(Ipv4Address ip, MacAddress* out_mac);
Status send_arp_request(Ipv4Address target_ip);
const ArpEntry* arp_table(size_t* out_count);

// Outbound ICMP Echo and UDP datagrams
Status send_icmp_echo_request(Ipv4Address dst_ip,
                              uint16_t identifier,
                              uint16_t sequence,
                              const uint8_t* payload,
                              size_t len);
Status send_icmp_echo_reply(Ipv4Address dst_ip,
                            uint16_t identifier,
                            uint16_t sequence,
                            const uint8_t* payload,
                            size_t len);

Status send_udp(Ipv4Address dst_ip,
                uint16_t src_port,
                uint16_t dst_port,
                const uint8_t* payload,
                size_t len);

void set_icmp_callback(IcmpEchoCallback cb, void* user_ctx);
void set_udp_callback(UdpRecvCallback cb, void* user_ctx);

// High-level network services
bool ping(Ipv4Address dst_ip, uint16_t seq, uint32_t timeout_ms, uint32_t* out_rtt_ms);
bool dhcp_discover(uint32_t timeout_ms);
bool resolve_dns_a(const char* hostname, Ipv4Address* out_ip, uint32_t timeout_ms = 2000);
bool sntp_query_unix_time(Ipv4Address server_ip, uint64_t* out_unix_seconds, uint32_t timeout_ms = 2000);
bool http_get(Ipv4Address server_ip,
              uint16_t port,
              const char* host_header,
              const char* path,
              char* out_response,
              size_t capacity,
              size_t* out_len,
              uint32_t timeout_ms = 3000);

// Raw stream TCP client API (used by TLS 1.3 client)
bool tcp_connect(Ipv4Address server_ip, uint16_t port, uint32_t timeout_ms = 3000);
bool tcp_send(const uint8_t* data, size_t len);
size_t tcp_recv(uint8_t* out_buf, size_t max_len, uint32_t timeout_ms = 2000);
void tcp_close();

// Address parsing/formatting helpers
bool parse_ipv4(const char* text, Ipv4Address* out_ip);
void format_ipv4(Ipv4Address ip, char* out, size_t cap);
void show_status();

// Network byte-order helpers
uint16_t htons(uint16_t val);
uint16_t ntohs(uint16_t val);
uint32_t htonl(uint32_t val);
uint32_t ntohl(uint32_t val);

// Internet ones'-complement checksum helper
uint16_t internet_checksum(const uint8_t* data, size_t len);

enum class ThreatKind : uint8_t {
    None = 0,
    DdosPacketFlood,
    DdosSynFlood,
    DdosIcmpFlood,
    DdosUdpFlood,
    ArpSpoofFlood,
    WormPortScan,
    WormExploitPayload,
    WormOutboundSpread
};

struct SafetyStatus {
    bool enabled;
    bool tripped_disconnected;
    ThreatKind last_threat;
    Ipv4Address suspect_ip;
    uint32_t rx_per_sec;
    uint32_t syn_per_sec;
    uint32_t icmp_per_sec;
    uint32_t udp_per_sec;
    uint32_t unique_ports_window;
    uint32_t total_incidents;
    uint64_t tripped_at_ms;
};

// Network Safety (Anti-DDoS & Anti-Worm auto-disconnect)
void set_safety_enabled(bool enabled);
bool reconnect_after_safety();
const SafetyStatus& safety_status();
const char* threat_kind_name(ThreatKind kind);
void trigger_safety_test(bool worm_mode);

const char* status_to_string(Status status);

} // namespace trist::net
