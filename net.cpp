// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "net.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/e1000.hpp"
#include "drivers/intel_wifi.hpp"
#include "drivers/pci.hpp"
#include "drivers/rtl8822be.hpp"
#include "kernel.hpp"
#include "services.hpp"

namespace trist::net {
namespace {

inline constexpr uint16_t kArpHtypeEthernet = 1u;
inline constexpr uint16_t kArpPtypeIpv4     = 0x0800u;
inline constexpr uint16_t kArpOpRequest     = 1u;
inline constexpr uint16_t kArpOpReply       = 2u;
inline constexpr size_t kArpFramePayloadLen = 28;

inline constexpr uint8_t kIpv4Version4      = 4u;
inline constexpr uint8_t kIpv4DefaultTtl    = 64u;

inline constexpr uint8_t kTcpFlagFin = 0x01u;
inline constexpr uint8_t kTcpFlagSyn = 0x02u;
inline constexpr uint8_t kTcpFlagRst = 0x04u;
inline constexpr uint8_t kTcpFlagPsh = 0x08u;
inline constexpr uint8_t kTcpFlagAck = 0x10u;

inline constexpr MacAddress kBroadcastMac = {{0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu}};
inline constexpr MacAddress kZeroMac      = {{0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u}};

NetConfig g_config{};
DriverOps g_ops{};
bool g_initialized = false;

Packet g_packet_pool[kMaxPacketPool];
ArpEntry g_arp_table[kArpTableSize];
size_t g_arp_next_slot = 0;

IcmpEchoCallback g_icmp_cb = nullptr;
void* g_icmp_ctx = nullptr;
UdpRecvCallback g_udp_cb = nullptr;
void* g_udp_ctx = nullptr;
uint16_t g_ip_ident = 1u;

// Minimal single-client TCP session state
struct TcpSession {
    bool active = false;
    bool syn_acked = false;
    bool peer_fin = false;
    bool reset = false;
    Ipv4Address remote_ip{};
    uint16_t local_port = 0;
    uint16_t remote_port = 0;
    uint32_t seq = 0;
    uint32_t ack = 0;
    char* rx_buf = nullptr;
    size_t rx_cap = 0;
    size_t rx_len = 0;
} g_tcp{};
char g_tcp_stream_buf[8192]{};

// Network Safety (Anti-DDoS / Anti-Worm auto-disconnect)
inline constexpr uint32_t kSafetyMaxRxPerSec       = 250;
inline constexpr uint32_t kSafetyMaxIcmpPerSec     = 40;
inline constexpr uint32_t kSafetyMaxSynPerSec      = 30;
inline constexpr uint32_t kSafetyMaxUdpPerSec      = 80;
inline constexpr uint32_t kSafetyMaxArpPerSec      = 50;
inline constexpr uint32_t kSafetyMaxUniquePorts    = 12;
inline constexpr size_t   kTrackedPortCap          = 16;

struct SafetyTracker {
    SafetyStatus status{true, false, ThreatKind::None, {{0, 0, 0, 0}}, 0, 0, 0, 0, 0, 0, 0};
    uint64_t window_start_ms = 0;
    uint32_t arp_per_sec = 0;
    uint16_t probed_ports[kTrackedPortCap]{};
    uint32_t probed_count = 0;
} g_safety{};

void zero_bytes(void* dst, size_t count) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < count; ++i) d[i] = 0;
}

void copy_bytes(void* dst, const void* src, size_t count) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < count; ++i) d[i] = s[i];
}

size_t cstr_len(const char* s) {
    size_t n = 0;
    if (s) while (s[n] != '\0') ++n;
    return n;
}

bool mac_equal(MacAddress a, MacAddress b) {
    for (size_t i = 0; i < kMacAddrLen; ++i) if (a.bytes[i] != b.bytes[i]) return false;
    return true;
}

bool ip_equal(Ipv4Address a, Ipv4Address b) {
    for (size_t i = 0; i < kIpv4AddrLen; ++i) if (a.bytes[i] != b.bytes[i]) return false;
    return true;
}

bool ip_is_zero(Ipv4Address ip) {
    for (size_t i = 0; i < kIpv4AddrLen; ++i) if (ip.bytes[i] != 0) return false;
    return true;
}

bool same_subnet(Ipv4Address a, Ipv4Address b, Ipv4Address mask) {
    for (size_t i = 0; i < kIpv4AddrLen; ++i) {
        if ((a.bytes[i] & mask.bytes[i]) != (b.bytes[i] & mask.bytes[i])) return false;
    }
    return true;
}

void write_be16(uint8_t* dst, uint16_t val) {
    const uint16_t be = htons(val);
    copy_bytes(dst, &be, sizeof(be));
}

uint16_t read_be16(const uint8_t* src) {
    uint16_t be = 0;
    copy_bytes(&be, src, sizeof(be));
    return ntohs(be);
}

void write_be32(uint8_t* dst, uint32_t val) {
    const uint32_t be = htonl(val);
    copy_bytes(dst, &be, sizeof(be));
}

uint32_t read_be32(const uint8_t* src) {
    uint32_t be = 0;
    copy_bytes(&be, src, sizeof(be));
    return ntohl(be);
}

uint16_t tcp_checksum(Ipv4Address src_ip, Ipv4Address dst_ip, const uint8_t* seg, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < 4; i += 2) {
        sum += static_cast<uint16_t>((src_ip.bytes[i] << 8) | src_ip.bytes[i + 1]);
        sum += static_cast<uint16_t>((dst_ip.bytes[i] << 8) | dst_ip.bytes[i + 1]);
    }
    sum += static_cast<uint16_t>(kIpProtoTcp);
    sum += static_cast<uint16_t>(len);

    size_t i = 0;
    while (i + 1 < len) {
        sum += static_cast<uint16_t>((seg[i] << 8) | seg[i + 1]);
        i += 2;
    }
    if (i < len) {
        sum += static_cast<uint16_t>(seg[i] << 8);
    }
    while ((sum >> 16) != 0) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return static_cast<uint16_t>(~sum);
}

void arp_insert_or_update(Ipv4Address ip, MacAddress mac) {
    if (ip_is_zero(ip) || mac_equal(mac, kZeroMac)) return;
    for (size_t i = 0; i < kArpTableSize; ++i) {
        if (g_arp_table[i].valid && ip_equal(g_arp_table[i].ip, ip)) {
            g_arp_table[i].mac = mac;
            return;
        }
    }
    for (size_t i = 0; i < kArpTableSize; ++i) {
        if (!g_arp_table[i].valid) {
            g_arp_table[i] = {ip, mac, true};
            return;
        }
    }
    g_arp_table[g_arp_next_slot] = {ip, mac, true};
    g_arp_next_slot = (g_arp_next_slot + 1) % kArpTableSize;
}

Ipv4Address next_hop_for(Ipv4Address dst_ip) {
    if (ip_is_zero(g_config.netmask) || ip_is_zero(g_config.gateway)) return dst_ip;
    if (same_subnet(g_config.ip, dst_ip, g_config.netmask)) return dst_ip;
    return g_config.gateway;
}

Status transmit_raw_frame(const uint8_t* frame, size_t len) {
    if (!g_initialized) return Status::NotInitialized;
    if (g_safety.status.tripped_disconnected || !g_config.link_up) return Status::LinkDown;
    if (frame == nullptr || len == 0 || len > kMaxFrameBytes) return Status::InvalidArg;
    if (g_ops.transmit == nullptr) return Status::TransmitFailed;
    if (!g_ops.transmit(g_ops.ctx, frame, len)) return Status::TransmitFailed;
    return Status::Ok;
}

void trip_network_safety(ThreatKind reason, Ipv4Address suspect) {
    if (g_safety.status.tripped_disconnected) return;
    g_safety.status.tripped_disconnected = true;
    g_safety.status.last_threat = reason;
    g_safety.status.suspect_ip = suspect;
    g_safety.status.tripped_at_ms = trist::arch::x86_64::uptime_ms_from_pit();
    ++g_safety.status.total_incidents;

    // Immediately sever hardware NIC link & mask RX/TX (Ethernet + Realtek/Intel Wi-Fi)
    drivers::e1000::disconnect_hardware();
    drivers::rtl8822be::disconnect_link();
    drivers::intel_wifi::disconnect_link();
    g_config.link_up = false;

    auto* sec = trist::security_state();
    if (sec) {
        ++sec->firewall_blocked_count;
    }

    services::log_event("net_safety", services::EventSeverity::Security, threat_kind_name(reason));
    services::push_notification("NETWORK DISCONNECTED", threat_kind_name(reason));
    console_write("[NET_SAFETY] ALERT: ");
    console_write(threat_kind_name(reason));
    console_write_line(" detected! Network interface disconnected for safety.");
}

void safety_rotate_window_if_needed() {
    const uint64_t now = trist::arch::x86_64::uptime_ms_from_pit();
    if (g_safety.window_start_ms == 0 || (now - g_safety.window_start_ms) >= 1000ULL) {
        g_safety.window_start_ms = now;
        g_safety.status.rx_per_sec = 0;
        g_safety.status.syn_per_sec = 0;
        g_safety.status.icmp_per_sec = 0;
        g_safety.status.udp_per_sec = 0;
        g_safety.status.unique_ports_window = 0;
        g_safety.arp_per_sec = 0;
        g_safety.probed_count = 0;
    }
}

bool is_worm_target_port(uint16_t port) {
    return port == 135u || port == 139u || port == 445u || port == 1433u ||
           port == 3389u || port == 4444u || port == 31337u;
}

bool has_nop_sled_or_exploit(const uint8_t* payload, size_t len) {
    if (!payload || len < 16) return false;
    size_t run = 0;
    for (size_t i = 0; i < len; ++i) {
        if (payload[i] == 0x90u) {
            if (++run >= 16) return true;
        } else {
            run = 0;
        }
    }
    return false;
}

void safety_record_port_probe(uint16_t port, Ipv4Address src_ip) {
    for (uint32_t i = 0; i < g_safety.probed_count; ++i) {
        if (g_safety.probed_ports[i] == port) return;
    }
    if (g_safety.probed_count < kTrackedPortCap) {
        g_safety.probed_ports[g_safety.probed_count++] = port;
    }
    g_safety.status.unique_ports_window = g_safety.probed_count;
    if (g_safety.probed_count >= kSafetyMaxUniquePorts) {
        trip_network_safety(ThreatKind::WormPortScan, src_ip);
    }
}

void safety_inspect_frame(const uint8_t* frame, size_t len) {
    if (!g_safety.status.enabled || g_safety.status.tripped_disconnected || !frame || len < kEthernetHeaderLen) {
        return;
    }
    safety_rotate_window_if_needed();
    ++g_safety.status.rx_per_sec;
    if (g_safety.status.rx_per_sec >= kSafetyMaxRxPerSec) {
        trip_network_safety(ThreatKind::DdosPacketFlood, {{0, 0, 0, 0}});
        return;
    }

    const uint16_t ethertype = read_be16(frame + 12);
    const uint8_t* payload = frame + kEthernetHeaderLen;
    const size_t plen = len - kEthernetHeaderLen;

    if (ethertype == kEtherTypeArp) {
        ++g_safety.arp_per_sec;
        if (g_safety.arp_per_sec >= kSafetyMaxArpPerSec) {
            Ipv4Address sip{};
            if (plen >= 18) copy_bytes(sip.bytes, payload + 14, 4);
            trip_network_safety(ThreatKind::ArpSpoofFlood, sip);
        }
        return;
    }

    if (ethertype != kEtherTypeIpv4 || plen < kIpv4MinHeaderLen) return;
    const size_t ihl = static_cast<size_t>(payload[0] & 0x0Fu) * 4u;
    if (ihl < kIpv4MinHeaderLen || ihl > plen) return;

    Ipv4Address src_ip{};
    copy_bytes(src_ip.bytes, payload + 12, kIpv4AddrLen);
    const uint8_t proto = payload[9];
    const uint8_t* l4 = payload + ihl;
    const size_t l4_len = plen - ihl;

    if (proto == kIpProtoIcmp) {
        ++g_safety.status.icmp_per_sec;
        if (g_safety.status.icmp_per_sec >= kSafetyMaxIcmpPerSec) {
            trip_network_safety(ThreatKind::DdosIcmpFlood, src_ip);
        }
    } else if (proto == kIpProtoUdp && l4_len >= kUdpHeaderLen) {
        ++g_safety.status.udp_per_sec;
        const uint16_t dport = read_be16(l4 + 2);
        if (dport != 68u && dport != 53001u && dport != 53123u) {
            safety_record_port_probe(dport, src_ip);
        }
        if (g_safety.status.udp_per_sec >= kSafetyMaxUdpPerSec) {
            trip_network_safety(ThreatKind::DdosUdpFlood, src_ip);
        } else if (has_nop_sled_or_exploit(l4 + kUdpHeaderLen, l4_len - kUdpHeaderLen)) {
            trip_network_safety(ThreatKind::WormExploitPayload, src_ip);
        }
    } else if (proto == kIpProtoTcp && l4_len >= kTcpMinHeaderLen) {
        const uint16_t dport = read_be16(l4 + 2);
        const uint8_t flags = l4[13];
        if ((flags & kTcpFlagSyn) != 0 && (flags & kTcpFlagAck) == 0) {
            ++g_safety.status.syn_per_sec;
            if (is_worm_target_port(dport)) {
                trip_network_safety(ThreatKind::WormExploitPayload, src_ip);
                return;
            }
            safety_record_port_probe(dport, src_ip);
            if (g_safety.status.syn_per_sec >= kSafetyMaxSynPerSec) {
                trip_network_safety(ThreatKind::DdosSynFlood, src_ip);
                return;
            }
        }
        const size_t doff = static_cast<size_t>((l4[12] >> 4) & 0xFu) * 4u;
        if (doff >= kTcpMinHeaderLen && doff < l4_len) {
            if (has_nop_sled_or_exploit(l4 + doff, l4_len - doff)) {
                trip_network_safety(ThreatKind::WormExploitPayload, src_ip);
            }
        }
    }
}

void write_ethernet_header(uint8_t* dst, MacAddress dst_mac, MacAddress src_mac, uint16_t ethertype) {
    copy_bytes(dst, dst_mac.bytes, kMacAddrLen);
    copy_bytes(dst + kMacAddrLen, src_mac.bytes, kMacAddrLen);
    write_be16(dst + 12, ethertype);
}

Status send_arp_packet(uint16_t opcode, MacAddress target_mac, Ipv4Address target_ip) {
    if (!g_initialized) return Status::NotInitialized;
    if (!g_config.link_up) return Status::LinkDown;

    const size_t total_len = kEthernetHeaderLen + kArpFramePayloadLen;
    uint8_t frame[kMaxFrameBytes];
    zero_bytes(frame, sizeof(frame));

    const MacAddress eth_dst = (opcode == kArpOpRequest) ? kBroadcastMac : target_mac;
    write_ethernet_header(frame, eth_dst, g_config.mac, kEtherTypeArp);

    uint8_t* arp = frame + kEthernetHeaderLen;
    write_be16(arp + 0, kArpHtypeEthernet);
    write_be16(arp + 2, kArpPtypeIpv4);
    arp[4] = static_cast<uint8_t>(kMacAddrLen);
    arp[5] = static_cast<uint8_t>(kIpv4AddrLen);
    write_be16(arp + 6, opcode);
    copy_bytes(arp + 8, g_config.mac.bytes, kMacAddrLen);
    copy_bytes(arp + 14, g_config.ip.bytes, kIpv4AddrLen);
    copy_bytes(arp + 18, target_mac.bytes, kMacAddrLen);
    copy_bytes(arp + 24, target_ip.bytes, kIpv4AddrLen);

    return transmit_raw_frame(frame, total_len);
}

Status send_ipv4_packet(Ipv4Address dst_ip,
                        uint8_t protocol,
                        const uint8_t* payload,
                        size_t payload_len,
                        bool broadcast = false) {
    if (!g_initialized) return Status::NotInitialized;
    if (!g_config.link_up) return Status::LinkDown;
    if (payload == nullptr && payload_len > 0) return Status::InvalidArg;
    if (payload_len > kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen) return Status::BufferTooSmall;

    MacAddress dst_mac{};
    if (broadcast || (dst_ip.bytes[0] == 255 && dst_ip.bytes[1] == 255 && dst_ip.bytes[2] == 255 && dst_ip.bytes[3] == 255)) {
        dst_mac = kBroadcastMac;
    } else {
        const Ipv4Address nh = next_hop_for(dst_ip);
        if (!arp_lookup(nh, &dst_mac)) {
            send_arp_request(nh);
            return Status::ArpPending;
        }
    }

    const size_t ip_total_len = kIpv4MinHeaderLen + payload_len;
    const size_t frame_len = kEthernetHeaderLen + ip_total_len;

    uint8_t frame[kMaxFrameBytes];
    zero_bytes(frame, sizeof(frame));
    write_ethernet_header(frame, dst_mac, g_config.mac, kEtherTypeIpv4);

    uint8_t* ip = frame + kEthernetHeaderLen;
    ip[0] = static_cast<uint8_t>((kIpv4Version4 << 4) | 5u);
    ip[1] = 0u;
    write_be16(ip + 2, static_cast<uint16_t>(ip_total_len));
    write_be16(ip + 4, g_ip_ident++);
    write_be16(ip + 6, 0u);
    ip[8] = kIpv4DefaultTtl;
    ip[9] = protocol;
    write_be16(ip + 10, 0u);
    copy_bytes(ip + 12, g_config.ip.bytes, kIpv4AddrLen);
    copy_bytes(ip + 16, dst_ip.bytes, kIpv4AddrLen);
    write_be16(ip + 10, internet_checksum(ip, kIpv4MinHeaderLen));

    if (payload_len > 0) {
        copy_bytes(ip + kIpv4MinHeaderLen, payload, payload_len);
    }
    return transmit_raw_frame(frame, frame_len);
}

Status send_ipv4_with_retry(Ipv4Address dst_ip, uint8_t proto, const uint8_t* payload, size_t len) {
    Status st = send_ipv4_packet(dst_ip, proto, payload, len);
    if (st == Status::ArpPending) {
        const uint64_t start = trist::arch::x86_64::uptime_ms_from_pit();
        while ((trist::arch::x86_64::uptime_ms_from_pit() - start) < 400) {
            poll();
            st = send_ipv4_packet(dst_ip, proto, payload, len);
            if (st != Status::ArpPending) break;
            asm volatile("pause");
        }
    }
    return st;
}

Status send_tcp_segment(Ipv4Address dst_ip,
                        uint16_t src_port,
                        uint16_t dst_port,
                        uint32_t seq,
                        uint32_t ack,
                        uint8_t flags,
                        const uint8_t* payload,
                        size_t len) {
    const size_t seg_len = kTcpMinHeaderLen + len;
    if (seg_len > kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen) {
        return Status::BufferTooSmall;
    }

    uint8_t seg[kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen];
    zero_bytes(seg, seg_len);
    write_be16(seg + 0, src_port);
    write_be16(seg + 2, dst_port);
    write_be32(seg + 4, seq);
    write_be32(seg + 8, ack);
    seg[12] = static_cast<uint8_t>((5u << 4)); // Data offset = 5 (20 bytes)
    seg[13] = flags;
    write_be16(seg + 14, 16384u); // Window
    write_be16(seg + 16, 0u);
    write_be16(seg + 18, 0u);
    if (len > 0 && payload != nullptr) {
        copy_bytes(seg + kTcpMinHeaderLen, payload, len);
    }
    const uint16_t csum = tcp_checksum(g_config.ip, dst_ip, seg, seg_len);
    write_be16(seg + 16, csum);

    return send_ipv4_with_retry(dst_ip, kIpProtoTcp, seg, seg_len);
}

void handle_arp_frame(const uint8_t* arp, size_t len) {
    if (arp == nullptr || len < kArpFramePayloadLen) return;
    const uint16_t htype = read_be16(arp + 0);
    const uint16_t ptype = read_be16(arp + 2);
    const uint8_t hlen = arp[4];
    const uint8_t plen = arp[5];
    const uint16_t oper = read_be16(arp + 6);
    if (htype != kArpHtypeEthernet || ptype != kArpPtypeIpv4 || hlen != kMacAddrLen || plen != kIpv4AddrLen) return;

    MacAddress sender_mac{};
    Ipv4Address sender_ip{};
    Ipv4Address target_ip{};
    copy_bytes(sender_mac.bytes, arp + 8, kMacAddrLen);
    copy_bytes(sender_ip.bytes, arp + 14, kIpv4AddrLen);
    copy_bytes(target_ip.bytes, arp + 24, kIpv4AddrLen);

    arp_insert_or_update(sender_ip, sender_mac);
    if (oper == kArpOpRequest && !ip_is_zero(g_config.ip) && ip_equal(target_ip, g_config.ip)) {
        send_arp_packet(kArpOpReply, sender_mac, sender_ip);
    }
}

void handle_icmp_frame(Ipv4Address src_ip, const uint8_t* icmp, size_t len) {
    if (icmp == nullptr || len < kIcmpMinHeaderLen) return;
    const uint8_t type = icmp[0];
    const uint8_t code = icmp[1];
    const uint16_t received_csum = read_be16(icmp + 2);

    uint8_t verify_buf[kMaxFrameBytes];
    if (len > sizeof(verify_buf)) return;
    copy_bytes(verify_buf, icmp, len);
    verify_buf[2] = 0;
    verify_buf[3] = 0;
    if (internet_checksum(verify_buf, len) != received_csum) return;

    const uint16_t ident = read_be16(icmp + 4);
    const uint16_t seq = read_be16(icmp + 6);
    if (type == kIcmpEchoReply && code == 0 && g_icmp_cb != nullptr) {
        g_icmp_cb(g_icmp_ctx, src_ip, ident, seq);
    }
    if (type == kIcmpEchoRequest && code == 0) {
        send_icmp_echo_reply(src_ip, ident, seq, icmp + kIcmpMinHeaderLen, len - kIcmpMinHeaderLen);
    }
}

void handle_udp_frame(Ipv4Address src_ip, const uint8_t* udp, size_t len) {
    if (udp == nullptr || len < kUdpHeaderLen) return;
    const uint16_t src_port = read_be16(udp + 0);
    const uint16_t dst_port = read_be16(udp + 2);
    const uint16_t udp_len = read_be16(udp + 4);
    if (udp_len < kUdpHeaderLen || static_cast<size_t>(udp_len) > len) return;

    const uint8_t* payload = udp + kUdpHeaderLen;
    const size_t payload_len = static_cast<size_t>(udp_len) - kUdpHeaderLen;
    if (g_udp_cb != nullptr) {
        g_udp_cb(g_udp_ctx, src_ip, src_port, dst_port, payload, payload_len);
    }
}

void handle_tcp_frame(Ipv4Address src_ip, const uint8_t* tcp, size_t len) {
    if (!g_tcp.active || tcp == nullptr || len < kTcpMinHeaderLen) return;
    const uint16_t src_port = read_be16(tcp + 0);
    const uint16_t dst_port = read_be16(tcp + 2);
    if (!ip_equal(src_ip, g_tcp.remote_ip) || src_port != g_tcp.remote_port || dst_port != g_tcp.local_port) {
        return;
    }
    const uint32_t peer_seq = read_be32(tcp + 4);
    const size_t hdr_len = static_cast<size_t>((tcp[12] >> 4) & 0xFu) * 4u;
    if (hdr_len < kTcpMinHeaderLen || hdr_len > len) return;
    const uint8_t flags = tcp[13];

    if (flags & kTcpFlagRst) {
        g_tcp.reset = true;
        return;
    }

    if ((flags & (kTcpFlagSyn | kTcpFlagAck)) == (kTcpFlagSyn | kTcpFlagAck) && !g_tcp.syn_acked) {
        g_tcp.ack = peer_seq + 1u;
        g_tcp.syn_acked = true;
        send_tcp_segment(g_tcp.remote_ip, g_tcp.local_port, g_tcp.remote_port, g_tcp.seq, g_tcp.ack, kTcpFlagAck, nullptr, 0);
        return;
    }

    const uint8_t* payload = tcp + hdr_len;
    const size_t payload_len = len - hdr_len;
    if (payload_len > 0 && peer_seq == g_tcp.ack) {
        if (g_tcp.rx_buf != nullptr && g_tcp.rx_len + 1 < g_tcp.rx_cap) {
            const size_t avail = (g_tcp.rx_cap - 1) - g_tcp.rx_len;
            const size_t to_copy = (payload_len < avail) ? payload_len : avail;
            copy_bytes(g_tcp.rx_buf + g_tcp.rx_len, payload, to_copy);
            g_tcp.rx_len += to_copy;
            g_tcp.rx_buf[g_tcp.rx_len] = '\0';
        }
        g_tcp.ack += static_cast<uint32_t>(payload_len);
        send_tcp_segment(g_tcp.remote_ip, g_tcp.local_port, g_tcp.remote_port, g_tcp.seq, g_tcp.ack, kTcpFlagAck, nullptr, 0);
    }

    if (flags & kTcpFlagFin) {
        g_tcp.ack += 1u;
        g_tcp.peer_fin = true;
        send_tcp_segment(g_tcp.remote_ip, g_tcp.local_port, g_tcp.remote_port, g_tcp.seq, g_tcp.ack, kTcpFlagAck | kTcpFlagFin, nullptr, 0);
        g_tcp.seq += 1u;
    }
}

void handle_ipv4_frame(const uint8_t* ip, size_t len) {
    if (ip == nullptr || len < kIpv4MinHeaderLen) return;
    const uint8_t version = static_cast<uint8_t>(ip[0] >> 4);
    const size_t ihl_bytes = static_cast<size_t>(ip[0] & 0x0Fu) * 4u;
    if (version != kIpv4Version4 || ihl_bytes < kIpv4MinHeaderLen || ihl_bytes > len) return;

    const uint16_t total_len = read_be16(ip + 2);
    if (total_len < ihl_bytes || static_cast<size_t>(total_len) > len) return;

    const uint16_t hdr_csum = read_be16(ip + 10);
    uint8_t hdr_copy[60];
    copy_bytes(hdr_copy, ip, ihl_bytes);
    hdr_copy[10] = 0;
    hdr_copy[11] = 0;
    if (internet_checksum(hdr_copy, ihl_bytes) != hdr_csum) return;

    Ipv4Address src_ip{};
    Ipv4Address dst_ip{};
    copy_bytes(src_ip.bytes, ip + 12, kIpv4AddrLen);
    copy_bytes(dst_ip.bytes, ip + 16, kIpv4AddrLen);

    if (!ip_is_zero(g_config.ip) && !ip_equal(dst_ip, g_config.ip) && dst_ip.bytes[3] != 255u) {
        return;
    }

    const uint8_t proto = ip[9];
    const uint8_t* l4_data = ip + ihl_bytes;
    const size_t l4_len = static_cast<size_t>(total_len) - ihl_bytes;

    if (proto == kIpProtoIcmp) {
        handle_icmp_frame(src_ip, l4_data, l4_len);
    } else if (proto == kIpProtoUdp) {
        handle_udp_frame(src_ip, l4_data, l4_len);
    } else if (proto == kIpProtoTcp) {
        handle_tcp_frame(src_ip, l4_data, l4_len);
    }
}

void process_ethernet_frame(const uint8_t* frame, size_t len) {
    if (frame == nullptr || len < kEthernetHeaderLen) return;
    safety_inspect_frame(frame, len);
    if (g_safety.status.tripped_disconnected) return;

    MacAddress dst_mac{};
    copy_bytes(dst_mac.bytes, frame, kMacAddrLen);
    const uint16_t ethertype = read_be16(frame + 12);

    if (!mac_equal(dst_mac, g_config.mac) && !mac_equal(dst_mac, kBroadcastMac)) return;

    const uint8_t* payload = frame + kEthernetHeaderLen;
    const size_t payload_len = len - kEthernetHeaderLen;
    if (ethertype == kEtherTypeArp) handle_arp_frame(payload, payload_len);
    else if (ethertype == kEtherTypeIpv4) handle_ipv4_frame(payload, payload_len);
}

// Ping wait context
struct PingState {
    bool received;
    Ipv4Address expected_ip;
    uint16_t ident;
    uint16_t seq;
};
void ping_cb(void* ctx, Ipv4Address src_ip, uint16_t ident, uint16_t seq) {
    auto* ps = static_cast<PingState*>(ctx);
    if (ps && ip_equal(src_ip, ps->expected_ip) && ident == ps->ident && seq == ps->seq) {
        ps->received = true;
    }
}

// Generic UDP single-packet waiter
struct UdpWaitState {
    bool received;
    uint16_t expected_dst_port;
    uint8_t buf[512];
    size_t len;
};
void udp_wait_cb(void* ctx, Ipv4Address, uint16_t, uint16_t dst_port, const uint8_t* payload, size_t len) {
    auto* ws = static_cast<UdpWaitState*>(ctx);
    if (!ws || ws->received || dst_port != ws->expected_dst_port) return;
    const size_t n = (len < sizeof(ws->buf)) ? len : sizeof(ws->buf);
    copy_bytes(ws->buf, payload, n);
    ws->len = n;
    ws->received = true;
}

} // namespace

Status init(const NetConfig& config, const DriverOps& ops) {
    if (mac_equal(config.mac, kZeroMac)) return Status::InvalidArg;
    g_config = config;
    g_ops = ops;
    g_arp_next_slot = 0;
    g_ip_ident = 1u;
    g_icmp_cb = nullptr;
    g_icmp_ctx = nullptr;
    g_udp_cb = nullptr;
    g_udp_ctx = nullptr;
    for (size_t i = 0; i < kMaxPacketPool; ++i) {
        zero_bytes(&g_packet_pool[i], sizeof(g_packet_pool[i]));
    }
    for (size_t i = 0; i < kArpTableSize; ++i) {
        zero_bytes(&g_arp_table[i], sizeof(g_arp_table[i]));
    }
    g_initialized = true;
    return Status::Ok;
}

bool probe_and_init_e1000() {
    const drivers::pci::Device* nic = drivers::pci::find_by_class(0x02, 0x00);
    if (nic != nullptr && nic->vendor_id != drivers::e1000::kVendorIntel) {
        for (size_t i = 0; i < drivers::pci::device_count(); ++i) {
            const auto* d = drivers::pci::get_device(i);
            if (d && drivers::e1000::is_supported_intel_nic(d->vendor_id, d->class_code, d->subclass)) {
                nic = d;
                break;
            }
        }
    }
    if (!nic || nic->vendor_id != drivers::e1000::kVendorIntel) return false;

    const uint64_t mmio_addr = drivers::pci::bar_address(*nic, 0);
    if (mmio_addr == 0) return false;
    drivers::pci::enable_bus_mastering(*nic);

    drivers::e1000::Config cfg{};
    cfg.mmio_base = reinterpret_cast<volatile uint8_t*>(mmio_addr);
    cfg.hhdm_offset = 0;
    cfg.ip = {{10, 0, 2, 15}};
    cfg.netmask = {{255, 255, 255, 0}};
    cfg.gateway = {{10, 0, 2, 2}};
    cfg.auto_init_net = true;

    if (drivers::e1000::init(cfg) != drivers::e1000::Status::Ok) return false;
    g_config.dns_server = {{10, 0, 2, 3}};
    (void)dhcp_discover(800);
    return true;
}

namespace {

bool rtl_tx_thunk(void*, const uint8_t* frame, size_t len) {
    return drivers::rtl8822be::transmit(frame, len);
}

size_t rtl_rx_thunk(void*, uint8_t* out_frame, size_t max_len) {
    return drivers::rtl8822be::poll_receive(out_frame, max_len);
}

bool iwl_tx_thunk(void*, const uint8_t* frame, size_t len) {
    return drivers::intel_wifi::transmit(frame, len);
}

size_t iwl_rx_thunk(void*, uint8_t* out_frame, size_t max_len) {
    return drivers::intel_wifi::poll_receive(out_frame, max_len);
}

} // namespace

bool probe_and_init_intel_wifi() {
    if (!drivers::intel_wifi::probe_and_init()) return false;

    NetConfig cfg{};
    drivers::intel_wifi::get_mac(cfg.mac.bytes);
    cfg.ip = {{192, 168, 1, 141}};
    cfg.netmask = {{255, 255, 255, 0}};
    cfg.gateway = {{192, 168, 1, 1}};
    cfg.dns_server = {{1, 1, 1, 1}};
    cfg.link_up = drivers::intel_wifi::state().link_up;

    DriverOps ops{};
    ops.ctx = nullptr;
    ops.transmit = iwl_tx_thunk;
    ops.poll_receive = iwl_rx_thunk;
    if (init(cfg, ops) != Status::Ok) return false;
    (void)dhcp_discover(800);
    return true;
}

bool probe_and_init_rtl8822be() {
    if (!drivers::rtl8822be::probe_and_init()) return false;

    NetConfig cfg{};
    drivers::rtl8822be::get_mac(cfg.mac.bytes);
    cfg.ip = {{192, 168, 1, 140}};
    cfg.netmask = {{255, 255, 255, 0}};
    cfg.gateway = {{192, 168, 1, 1}};
    cfg.dns_server = {{1, 1, 1, 1}};
    cfg.link_up = drivers::rtl8822be::state().link_up;

    DriverOps ops{};
    ops.ctx = nullptr;
    ops.transmit = rtl_tx_thunk;
    ops.poll_receive = rtl_rx_thunk;
    if (init(cfg, ops) != Status::Ok) return false;
    (void)dhcp_discover(800);
    return true;
}

bool probe_and_init_nic() {
    if (probe_and_init_e1000()) return true;
    if (probe_and_init_intel_wifi()) return true;
    return probe_and_init_rtl8822be();
}

bool is_initialized() { return g_initialized; }
void set_link_up(bool up) { g_config.link_up = up; }
void set_ip_config(Ipv4Address ip, Ipv4Address netmask, Ipv4Address gateway, Ipv4Address dns) {
    g_config.ip = ip;
    g_config.netmask = netmask;
    g_config.gateway = gateway;
    g_config.dns_server = dns;
}
const NetConfig& config() { return g_config; }

Packet* alloc_packet() {
    for (size_t i = 0; i < kMaxPacketPool; ++i) {
        if (!g_packet_pool[i].in_use) {
            zero_bytes(&g_packet_pool[i], sizeof(g_packet_pool[i]));
            g_packet_pool[i].in_use = true;
            return &g_packet_pool[i];
        }
    }
    return nullptr;
}

void free_packet(Packet* pkt) {
    if (pkt == nullptr) return;
    for (size_t i = 0; i < kMaxPacketPool; ++i) {
        if (&g_packet_pool[i] == pkt) {
            zero_bytes(pkt, sizeof(*pkt));
            pkt->in_use = false;
            return;
        }
    }
}

size_t free_packet_count() {
    size_t count = 0;
    for (size_t i = 0; i < kMaxPacketPool; ++i) if (!g_packet_pool[i].in_use) ++count;
    return count;
}

void poll() {
    if (!g_initialized || !g_config.link_up || g_ops.poll_receive == nullptr) return;
    Packet* pkt = alloc_packet();
    if (pkt == nullptr) return;
    while (true) {
        if (g_safety.status.tripped_disconnected) break;
        const size_t rx_len = g_ops.poll_receive(g_ops.ctx, pkt->data, kMaxFrameBytes);
        if (rx_len == 0) break;
        pkt->length = (rx_len > kMaxFrameBytes) ? kMaxFrameBytes : rx_len;
        process_ethernet_frame(pkt->data, pkt->length);
        zero_bytes(pkt->data, pkt->length);
        pkt->length = 0;
    }
    free_packet(pkt);
}

bool arp_lookup(Ipv4Address ip, MacAddress* out_mac) {
    if (out_mac == nullptr || ip_is_zero(ip)) return false;
    for (size_t i = 0; i < kArpTableSize; ++i) {
        if (g_arp_table[i].valid && ip_equal(g_arp_table[i].ip, ip)) {
            *out_mac = g_arp_table[i].mac;
            return true;
        }
    }
    return false;
}

Status send_arp_request(Ipv4Address target_ip) {
    if (!g_initialized) return Status::NotInitialized;
    if (ip_is_zero(target_ip)) return Status::InvalidArg;
    return send_arp_packet(kArpOpRequest, kZeroMac, target_ip);
}

const ArpEntry* arp_table(size_t* out_count) {
    if (out_count != nullptr) *out_count = kArpTableSize;
    return g_arp_table;
}

Status send_icmp_echo_request(Ipv4Address dst_ip, uint16_t identifier, uint16_t sequence, const uint8_t* payload, size_t len) {
    if (!g_initialized) return Status::NotInitialized;
    const size_t icmp_len = kIcmpMinHeaderLen + len;
    const size_t max_icmp = kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen;
    if (icmp_len > max_icmp) return Status::BufferTooSmall;
    uint8_t icmp_buf[kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen];
    zero_bytes(icmp_buf, icmp_len);
    icmp_buf[0] = kIcmpEchoRequest;
    icmp_buf[1] = 0;
    write_be16(icmp_buf + 4, identifier);
    write_be16(icmp_buf + 6, sequence);
    if (len > 0 && payload != nullptr) copy_bytes(icmp_buf + kIcmpMinHeaderLen, payload, len);
    write_be16(icmp_buf + 2, internet_checksum(icmp_buf, icmp_len));
    return send_ipv4_with_retry(dst_ip, kIpProtoIcmp, icmp_buf, icmp_len);
}

Status send_icmp_echo_reply(Ipv4Address dst_ip, uint16_t identifier, uint16_t sequence, const uint8_t* payload, size_t len) {
    if (!g_initialized) return Status::NotInitialized;
    const size_t icmp_len = kIcmpMinHeaderLen + len;
    const size_t max_icmp = kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen;
    if (icmp_len > max_icmp) return Status::BufferTooSmall;
    uint8_t icmp_buf[kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen];
    zero_bytes(icmp_buf, icmp_len);
    icmp_buf[0] = kIcmpEchoReply;
    icmp_buf[1] = 0;
    write_be16(icmp_buf + 4, identifier);
    write_be16(icmp_buf + 6, sequence);
    if (len > 0 && payload != nullptr) copy_bytes(icmp_buf + kIcmpMinHeaderLen, payload, len);
    write_be16(icmp_buf + 2, internet_checksum(icmp_buf, icmp_len));
    return send_ipv4_packet(dst_ip, kIpProtoIcmp, icmp_buf, icmp_len);
}

Status send_udp(Ipv4Address dst_ip, uint16_t src_port, uint16_t dst_port, const uint8_t* payload, size_t len) {
    if (!g_initialized) return Status::NotInitialized;
    const size_t udp_len = kUdpHeaderLen + len;
    const size_t max_udp = kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen;
    if (udp_len > max_udp || udp_len > 0xFFFFu) return Status::BufferTooSmall;
    uint8_t udp_buf[kMaxFrameBytes - kEthernetHeaderLen - kIpv4MinHeaderLen];
    zero_bytes(udp_buf, udp_len);
    write_be16(udp_buf + 0, src_port);
    write_be16(udp_buf + 2, dst_port);
    write_be16(udp_buf + 4, static_cast<uint16_t>(udp_len));
    write_be16(udp_buf + 6, 0u);
    if (len > 0 && payload != nullptr) copy_bytes(udp_buf + kUdpHeaderLen, payload, len);
    const bool bcast = (dst_ip.bytes[0] == 255 && dst_ip.bytes[1] == 255 && dst_ip.bytes[2] == 255 && dst_ip.bytes[3] == 255);
    return bcast ? send_ipv4_packet(dst_ip, kIpProtoUdp, udp_buf, udp_len, true)
                 : send_ipv4_with_retry(dst_ip, kIpProtoUdp, udp_buf, udp_len);
}

void set_icmp_callback(IcmpEchoCallback cb, void* user_ctx) {
    g_icmp_cb = cb;
    g_icmp_ctx = user_ctx;
}

void set_udp_callback(UdpRecvCallback cb, void* user_ctx) {
    g_udp_cb = cb;
    g_udp_ctx = user_ctx;
}

bool ping(Ipv4Address dst_ip, uint16_t seq, uint32_t timeout_ms, uint32_t* out_rtt_ms) {
    if (!g_initialized || !g_config.link_up) return false;
    PingState ps{false, dst_ip, 0x5452u, seq};
    set_icmp_callback(ping_cb, &ps);

    const uint8_t payload[8] = {'T','R','I','S','T','O','S','!'};
    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    if (send_icmp_echo_request(dst_ip, ps.ident, seq, payload, sizeof(payload)) != Status::Ok) {
        set_icmp_callback(nullptr, nullptr);
        return false;
    }

    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        if (ps.received) {
            if (out_rtt_ms) *out_rtt_ms = static_cast<uint32_t>(trist::arch::x86_64::uptime_ms_from_pit() - t0);
            set_icmp_callback(nullptr, nullptr);
            return true;
        }
        asm volatile("pause");
    }
    set_icmp_callback(nullptr, nullptr);
    return false;
}

bool dhcp_discover(uint32_t timeout_ms) {
    if (!g_initialized || !g_config.link_up) return false;
    uint8_t pkt[300]{};
    pkt[0] = 1; // BOOTREQUEST
    pkt[1] = 1; // Ethernet
    pkt[2] = 6; // HLEN
    write_be32(pkt + 4, 0x54524953u); // XID "TRIS"
    write_be16(pkt + 10, 0x8000u); // Broadcast flag
    copy_bytes(pkt + 28, g_config.mac.bytes, kMacAddrLen);
    // Magic cookie 99.130.83.99
    pkt[236] = 99; pkt[237] = 130; pkt[238] = 83; pkt[239] = 99;
    pkt[240] = 53; pkt[241] = 1; pkt[242] = 1; // Option 53: DHCPDISCOVER
    pkt[243] = 55; pkt[244] = 3; pkt[245] = 1; pkt[246] = 3; pkt[247] = 6; // Param list: mask, router, dns
    pkt[248] = 255;

    UdpWaitState ws{};
    ws.expected_dst_port = 68;
    set_udp_callback(udp_wait_cb, &ws);

    const Ipv4Address old_ip = g_config.ip;
    g_config.ip = {{0, 0, 0, 0}};
    (void)send_udp({{255, 255, 255, 255}}, 68, 67, pkt, 250);

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        if (ws.received && ws.len >= 244 && ws.buf[0] == 2) {
            Ipv4Address offered{};
            copy_bytes(offered.bytes, ws.buf + 16, 4);
            Ipv4Address mask = {{255, 255, 255, 0}};
            Ipv4Address gw = {{10, 0, 2, 2}};
            Ipv4Address dns = {{10, 0, 2, 3}};
            size_t opt = 240;
            while (opt < ws.len && ws.buf[opt] != 255) {
                const uint8_t code = ws.buf[opt++];
                if (code == 0) continue;
                if (opt >= ws.len) break;
                const uint8_t olen = ws.buf[opt++];
                if (opt + olen > ws.len) break;
                if (code == 1 && olen >= 4) copy_bytes(mask.bytes, &ws.buf[opt], 4);
                else if (code == 3 && olen >= 4) copy_bytes(gw.bytes, &ws.buf[opt], 4);
                else if (code == 6 && olen >= 4) copy_bytes(dns.bytes, &ws.buf[opt], 4);
                opt += olen;
            }
            if (!ip_is_zero(offered)) {
                // Send RFC 2131 DHCPREQUEST to complete the lease handshake
                uint8_t req[300]{};
                req[0] = 1; req[1] = 1; req[2] = 6;
                write_be32(req + 4, 0x54524953u);
                write_be16(req + 10, 0x8000u);
                copy_bytes(req + 28, g_config.mac.bytes, kMacAddrLen);
                req[236] = 99; req[237] = 130; req[238] = 83; req[239] = 99;
                req[240] = 53; req[241] = 1; req[242] = 3; // DHCPREQUEST
                req[243] = 50; req[244] = 4; copy_bytes(req + 245, offered.bytes, 4);
                req[249] = 255;
                (void)send_udp({{255, 255, 255, 255}}, 68, 67, req, 252);
                const uint64_t t1 = trist::arch::x86_64::uptime_ms_from_pit();
                while ((trist::arch::x86_64::uptime_ms_from_pit() - t1) < 150) {
                    poll();
                    asm volatile("pause");
                }

                set_ip_config(offered, mask, gw, dns);
                set_udp_callback(nullptr, nullptr);
                return true;
            }
        }
        asm volatile("pause");
    }

    g_config.ip = old_ip;
    set_udp_callback(nullptr, nullptr);
    return false;
}

bool resolve_dns_a(const char* hostname, Ipv4Address* out_ip, uint32_t timeout_ms) {
    if (!g_initialized || !g_config.link_up || !hostname || !out_ip) return false;
    if (parse_ipv4(hostname, out_ip)) return true;

    Ipv4Address dns = g_config.dns_server;
    if (ip_is_zero(dns)) dns = {{10, 0, 2, 3}};

    uint8_t q[256]{};
    write_be16(q + 0, 0x5452u); // ID
    write_be16(q + 2, 0x0100u); // Standard recursive query
    write_be16(q + 4, 1u);      // QDCOUNT = 1

    size_t pos = 12;
    size_t i = 0;
    while (hostname[i] != '\0' && pos + 64 < sizeof(q)) {
        size_t len_pos = pos++;
        uint8_t label_len = 0;
        while (hostname[i] != '\0' && hostname[i] != '.' && pos < sizeof(q) - 6) {
            q[pos++] = static_cast<uint8_t>(hostname[i++]);
            ++label_len;
        }
        q[len_pos] = label_len;
        if (hostname[i] == '.') ++i;
    }
    q[pos++] = 0; // Root label
    write_be16(q + pos, 1u); pos += 2; // QTYPE = A
    write_be16(q + pos, 1u); pos += 2; // QCLASS = IN

    UdpWaitState ws{};
    ws.expected_dst_port = 53001u;
    set_udp_callback(udp_wait_cb, &ws);

    if (send_udp(dns, 53001u, 53u, q, pos) != Status::Ok) {
        set_udp_callback(nullptr, nullptr);
        return false;
    }

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        if (ws.received && ws.len >= 12) {
            const uint16_t ancount = read_be16(ws.buf + 6);
            size_t rp = 12;
            // Skip QNAME
            while (rp < ws.len && ws.buf[rp] != 0) {
                if ((ws.buf[rp] & 0xC0u) == 0xC0u) { rp += 2; break; }
                rp += 1 + ws.buf[rp];
            }
            if (rp < ws.len && ws.buf[rp] == 0) ++rp;
            rp += 4; // QTYPE + QCLASS

            for (uint16_t a = 0; a < ancount && rp + 12 <= ws.len; ++a) {
                if ((ws.buf[rp] & 0xC0u) == 0xC0u) rp += 2;
                else {
                    while (rp < ws.len && ws.buf[rp] != 0) rp += 1 + ws.buf[rp];
                    ++rp;
                }
                if (rp + 10 > ws.len) break;
                const uint16_t rtype = read_be16(ws.buf + rp);
                const uint16_t rdlen = read_be16(ws.buf + rp + 8);
                rp += 10;
                if (rtype == 1 && rdlen == 4 && rp + 4 <= ws.len) {
                    copy_bytes(out_ip->bytes, ws.buf + rp, 4);
                    set_udp_callback(nullptr, nullptr);
                    return true;
                }
                rp += rdlen;
            }
            break;
        }
        asm volatile("pause");
    }

    set_udp_callback(nullptr, nullptr);
    return false;
}

bool sntp_query_unix_time(Ipv4Address server_ip, uint64_t* out_unix_seconds, uint32_t timeout_ms) {
    if (!g_initialized || !g_config.link_up || !out_unix_seconds) return false;
    uint8_t ntp[48]{};
    ntp[0] = 0x23u; // LI=0, VN=4, Mode=3 (Client)

    UdpWaitState ws{};
    ws.expected_dst_port = 53123u;
    set_udp_callback(udp_wait_cb, &ws);

    if (send_udp(server_ip, 53123u, 123u, ntp, sizeof(ntp)) != Status::Ok) {
        set_udp_callback(nullptr, nullptr);
        return false;
    }

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while ((trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        if (ws.received && ws.len >= 48) {
            const uint32_t ntp_secs = read_be32(ws.buf + 40);
            constexpr uint64_t kNtpToUnixOffset = 2208988800ULL;
            if (ntp_secs > kNtpToUnixOffset) {
                *out_unix_seconds = static_cast<uint64_t>(ntp_secs) - kNtpToUnixOffset;
                set_udp_callback(nullptr, nullptr);
                return true;
            }
            break;
        }
        asm volatile("pause");
    }
    set_udp_callback(nullptr, nullptr);
    return false;
}

bool http_get(Ipv4Address server_ip,
              uint16_t port,
              const char* host_header,
              const char* path,
              char* out_response,
              size_t capacity,
              size_t* out_len,
              uint32_t timeout_ms) {
    if (out_len) *out_len = 0;
    if (!g_initialized || !g_config.link_up || !out_response || capacity < 2) return false;

    g_tcp = TcpSession{};
    g_tcp.active = true;
    g_tcp.remote_ip = server_ip;
    g_tcp.local_port = static_cast<uint16_t>(49152u + (g_ip_ident & 0x3FFFu));
    g_tcp.remote_port = port;
    g_tcp.seq = 0x10203040u + g_ip_ident;
    g_tcp.ack = 0;
    g_tcp.rx_buf = out_response;
    g_tcp.rx_cap = capacity;
    g_tcp.rx_len = 0;
    out_response[0] = '\0';

    if (send_tcp_segment(server_ip, g_tcp.local_port, port, g_tcp.seq, 0, kTcpFlagSyn, nullptr, 0) != Status::Ok) {
        g_tcp.active = false;
        return false;
    }
    g_tcp.seq += 1u;

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while (!g_tcp.syn_acked && !g_tcp.reset && (trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        asm volatile("pause");
    }
    if (!g_tcp.syn_acked || g_tcp.reset) {
        g_tcp.active = false;
        return false;
    }

    char req[512];
    size_t rpos = 0;
    auto append_str = [&](const char* s) {
        for (size_t i = 0; s && s[i] != '\0' && rpos + 1 < sizeof(req); ++i) req[rpos++] = s[i];
    };
    append_str("GET ");
    append_str((path && path[0]) ? path : "/");
    append_str(" HTTP/1.1\r\nHost: ");
    append_str((host_header && host_header[0]) ? host_header : "localhost");
    append_str("\r\nUser-Agent: TristOS/4.1.5\r\nConnection: close\r\n\r\n");

    (void)send_tcp_segment(server_ip, g_tcp.local_port, port, g_tcp.seq, g_tcp.ack,
                           kTcpFlagAck | kTcpFlagPsh, reinterpret_cast<const uint8_t*>(req), rpos);
    g_tcp.seq += static_cast<uint32_t>(rpos);

    while (!g_tcp.peer_fin && !g_tcp.reset && (trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        asm volatile("pause");
    }

    if (out_len) *out_len = g_tcp.rx_len;
    const bool ok = g_tcp.rx_len > 0;
    g_tcp.active = false;
    return ok;
}

bool tcp_connect(Ipv4Address server_ip, uint16_t port, uint32_t timeout_ms) {
    if (!g_initialized || !g_config.link_up || port == 0) return false;
    g_tcp = TcpSession{};
    g_tcp.active = true;
    g_tcp.remote_ip = server_ip;
    g_tcp.local_port = static_cast<uint16_t>(49152u + (++g_ip_ident & 0x3FFFu));
    g_tcp.remote_port = port;
    g_tcp.seq = 0x20406080u + g_ip_ident;
    g_tcp.ack = 0;
    g_tcp.rx_buf = g_tcp_stream_buf;
    g_tcp.rx_cap = sizeof(g_tcp_stream_buf);
    g_tcp.rx_len = 0;

    if (send_tcp_segment(server_ip, g_tcp.local_port, port, g_tcp.seq, 0, kTcpFlagSyn, nullptr, 0) != Status::Ok) {
        g_tcp.active = false;
        return false;
    }
    g_tcp.seq += 1u;

    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while (!g_tcp.syn_acked && !g_tcp.reset && (trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        asm volatile("pause");
    }
    if (!g_tcp.syn_acked || g_tcp.reset) {
        g_tcp.active = false;
        return false;
    }
    return true;
}

bool tcp_send(const uint8_t* data, size_t len) {
    if (!g_tcp.active || g_tcp.reset || (!data && len > 0)) return false;
    size_t sent = 0;
    while (sent < len) {
        const size_t chunk = (len - sent > 1200u) ? 1200u : (len - sent);
        if (send_tcp_segment(g_tcp.remote_ip, g_tcp.local_port, g_tcp.remote_port,
                             g_tcp.seq, g_tcp.ack, kTcpFlagAck | kTcpFlagPsh,
                             data + sent, chunk) != Status::Ok) {
            return false;
        }
        g_tcp.seq += static_cast<uint32_t>(chunk);
        sent += chunk;
    }
    return true;
}

size_t tcp_recv(uint8_t* out_buf, size_t max_len, uint32_t timeout_ms) {
    if (!g_tcp.active || !out_buf || max_len == 0) return 0;
    const uint64_t t0 = trist::arch::x86_64::uptime_ms_from_pit();
    while (g_tcp.rx_len == 0 && !g_tcp.peer_fin && !g_tcp.reset &&
           (trist::arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        poll();
        asm volatile("pause");
    }
    if (g_tcp.rx_len == 0) return 0;
    const size_t take = (g_tcp.rx_len < max_len) ? g_tcp.rx_len : max_len;
    copy_bytes(out_buf, g_tcp_stream_buf, take);
    const size_t remain = g_tcp.rx_len - take;
    if (remain > 0) copy_bytes(g_tcp_stream_buf, g_tcp_stream_buf + take, remain);
    g_tcp.rx_len = remain;
    return take;
}

void tcp_close() {
    if (!g_tcp.active) return;
    (void)send_tcp_segment(g_tcp.remote_ip, g_tcp.local_port, g_tcp.remote_port,
                           g_tcp.seq, g_tcp.ack, kTcpFlagFin | kTcpFlagAck, nullptr, 0);
    g_tcp.active = false;
}

bool parse_ipv4(const char* text, Ipv4Address* out_ip) {
    if (!text || !out_ip) return false;
    uint32_t parts[4]{};
    size_t idx = 0;
    uint32_t cur = 0;
    bool has_digit = false;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const char c = text[i];
        if (c >= '0' && c <= '9') {
            cur = cur * 10u + static_cast<uint32_t>(c - '0');
            if (cur > 255u) return false;
            has_digit = true;
        } else if (c == '.') {
            if (!has_digit || idx >= 3) return false;
            parts[idx++] = cur;
            cur = 0;
            has_digit = false;
        } else {
            return false;
        }
    }
    if (!has_digit || idx != 3) return false;
    parts[3] = cur;
    for (size_t k = 0; k < 4; ++k) out_ip->bytes[k] = static_cast<uint8_t>(parts[k]);
    return true;
}

void format_ipv4(Ipv4Address ip, char* out, size_t cap) {
    if (!out || cap == 0) return;
    size_t pos = 0;
    for (size_t k = 0; k < 4; ++k) {
        uint8_t v = ip.bytes[k];
        char digits[4];
        size_t n = 0;
        if (v == 0) digits[n++] = '0';
        else {
            while (v > 0) { digits[n++] = static_cast<char>('0' + (v % 10)); v /= 10; }
        }
        while (n > 0 && pos + 1 < cap) out[pos++] = digits[--n];
        if (k < 3 && pos + 1 < cap) out[pos++] = '.';
    }
    out[pos] = '\0';
}

void show_status() {
    if (!g_initialized) {
        console_write_line("Network: not initialized (no supported NIC detected)");
        return;
    }
    char ip_s[20], mask_s[20], gw_s[20];
    format_ipv4(g_config.ip, ip_s, sizeof(ip_s));
    format_ipv4(g_config.netmask, mask_s, sizeof(mask_s));
    format_ipv4(g_config.gateway, gw_s, sizeof(gw_s));
    console_write("Network: e1000 ");
    if (g_safety.status.tripped_disconnected) console_write("[SAFETY DISCONNECTED] ");
    else console_write(g_config.link_up ? "[LINK UP] " : "[LINK DOWN] ");
    console_write("IP="); console_write(ip_s);
    console_write(" Mask="); console_write(mask_s);
    console_write(" GW="); console_write_line(gw_s);
}

void set_safety_enabled(bool enabled) {
    g_safety.status.enabled = enabled;
}

bool reconnect_after_safety() {
    g_safety.status.tripped_disconnected = false;
    g_safety.status.last_threat = ThreatKind::None;
    g_safety.status.rx_per_sec = 0;
    g_safety.status.syn_per_sec = 0;
    g_safety.status.icmp_per_sec = 0;
    g_safety.status.udp_per_sec = 0;
    g_safety.status.unique_ports_window = 0;
    g_safety.arp_per_sec = 0;
    g_safety.probed_count = 0;
    g_safety.window_start_ms = trist::arch::x86_64::uptime_ms_from_pit();
    drivers::e1000::reconnect_hardware();
    if (drivers::intel_wifi::is_initialized()) {
        drivers::intel_wifi::set_rf_enabled(true);
    }
    if (drivers::rtl8822be::is_initialized()) {
        drivers::rtl8822be::set_rf_enabled(true);
    }
    if (g_initialized) {
        if (drivers::e1000::is_initialized()) g_config.link_up = drivers::e1000::link_up();
        else if (drivers::rtl8822be::is_initialized()) g_config.link_up = drivers::rtl8822be::state().link_up;
        else g_config.link_up = true;
    }
    services::log_event("net_safety", services::EventSeverity::Info, "NIC reconnected after safety lockout");
    return g_config.link_up;
}

const SafetyStatus& safety_status() {
    return g_safety.status;
}

const char* threat_kind_name(ThreatKind kind) {
    switch (kind) {
        case ThreatKind::None:               return "None";
        case ThreatKind::DdosPacketFlood:    return "DDoS Packet Flood";
        case ThreatKind::DdosSynFlood:       return "DDoS TCP SYN Flood";
        case ThreatKind::DdosIcmpFlood:      return "DDoS ICMP Flood";
        case ThreatKind::DdosUdpFlood:       return "DDoS UDP Flood";
        case ThreatKind::ArpSpoofFlood:      return "ARP Flood / Spoof";
        case ThreatKind::WormPortScan:       return "Worm / Port Sweep";
        case ThreatKind::WormExploitPayload: return "Worm Exploit / SMB Probe";
        case ThreatKind::WormOutboundSpread: return "Worm Outbound Spread";
        default:                             return "Unknown Threat";
    }
}

void trigger_safety_test(bool worm_mode) {
    uint8_t frame[64]{};
    copy_bytes(frame, g_config.mac.bytes, kMacAddrLen);
    write_be16(frame + 12, kEtherTypeIpv4);
    uint8_t* ip = frame + kEthernetHeaderLen;
    ip[0] = 0x45;
    write_be16(ip + 2, 40);
    ip[9] = worm_mode ? kIpProtoTcp : kIpProtoIcmp;
    ip[12] = 192; ip[13] = 168; ip[14] = 99; ip[15] = 66; // Simulated attacker IP
    copy_bytes(ip + 16, g_config.ip.bytes, 4);

    if (worm_mode) {
        uint8_t* tcp = ip + kIpv4MinHeaderLen;
        write_be16(tcp + 0, 51337u);
        write_be16(tcp + 2, 445u); // SMB worm port probe
        tcp[12] = 0x50;
        tcp[13] = kTcpFlagSyn;
        safety_inspect_frame(frame, sizeof(frame));
    } else {
        for (uint32_t i = 0; i <= kSafetyMaxIcmpPerSec && !g_safety.status.tripped_disconnected; ++i) {
            safety_inspect_frame(frame, sizeof(frame));
        }
    }
}

uint16_t htons(uint16_t val) { return static_cast<uint16_t>((val >> 8) | (val << 8)); }
uint16_t ntohs(uint16_t val) { return htons(val); }
uint32_t htonl(uint32_t val) {
    return ((val & 0x000000FFu) << 24) | ((val & 0x0000FF00u) << 8) |
           ((val & 0x00FF0000u) >> 8)  | ((val & 0xFF000000u) >> 24);
}
uint32_t ntohl(uint32_t val) { return htonl(val); }

uint16_t internet_checksum(const uint8_t* data, size_t len) {
    if (data == nullptr || len == 0) return 0u;
    uint32_t sum = 0u;
    size_t i = 0;
    while (i + 1 < len) {
        sum += static_cast<uint16_t>((static_cast<uint16_t>(data[i]) << 8) | static_cast<uint16_t>(data[i + 1]));
        i += 2;
    }
    if (i < len) sum += static_cast<uint16_t>(static_cast<uint16_t>(data[i]) << 8);
    while ((sum >> 16) != 0u) sum = (sum & 0xFFFFu) + (sum >> 16);
    return static_cast<uint16_t>(~sum);
}

const char* status_to_string(Status status) {
    switch (status) {
        case Status::Ok:             return "Ok";
        case Status::InvalidArg:     return "InvalidArg";
        case Status::NotInitialized: return "NotInitialized";
        case Status::NoBuffer:       return "NoBuffer";
        case Status::LinkDown:       return "LinkDown";
        case Status::ArpPending:     return "ArpPending";
        case Status::Dropped:        return "Dropped";
        case Status::BufferTooSmall: return "BufferTooSmall";
        case Status::TransmitFailed: return "TransmitFailed";
        case Status::Timeout:        return "Timeout";
        default:                     return "UnknownStatus";
    }
}

} // namespace trist::net
