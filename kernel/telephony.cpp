// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "telephony.hpp"
#include "arch/x86_64/idt.hpp"
#include "kernel.hpp"

namespace trist::telephony {

static uint8_t inb(uint16_t port) {
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void outb(uint16_t port, uint8_t value) {
    asm volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static bool serial_present(uint16_t port) {
    outb(static_cast<uint16_t>(port + 1), 0);
    outb(static_cast<uint16_t>(port + 3), 0x80);
    outb(static_cast<uint16_t>(port), 1);
    outb(static_cast<uint16_t>(port + 1), 0);
    outb(static_cast<uint16_t>(port + 3), 3);
    outb(static_cast<uint16_t>(port + 2), 0xc7);
    outb(static_cast<uint16_t>(port + 4), 0x0b);
    return (inb(static_cast<uint16_t>(port + 5)) & 0x20) != 0;
}

void initialize(State* state) {
    *state = State{};
    state->peer_mru = 1500;
    if (serial_present(0x3f8)) { state->base_port = 0x3f8; state->modem_detected = true; }
    else if (serial_present(0x2f8)) { state->base_port = 0x2f8; state->modem_detected = true; }
}

void show_status(const State* state) {
    console_write("Telephone: ");
    console_write_line(state->modem_detected ? "serial modem detected" : "no serial modem detected");
    console_write("Dial-up PPP: ");
    if (state->dialup_connected) {
        console_write("CONNECTED  IP=");
        console_write_dec(state->local_ip[0]); console_write(".");
        console_write_dec(state->local_ip[1]); console_write(".");
        console_write_dec(state->local_ip[2]); console_write(".");
        console_write_dec(state->local_ip[3]);
        console_write("  TX="); console_write_dec(state->ppp_tx_frames);
        console_write(" RX="); console_write_dec(state->ppp_rx_frames);
        console_write_line("");
    } else {
        console_write_line("disconnected (LCP/IPCP ready)");
    }
}

namespace {

inline constexpr uint16_t kPppProtoIp   = 0x0021u;
inline constexpr uint16_t kPppProtoIpcp = 0x8021u;
inline constexpr uint16_t kPppProtoPap  = 0xC023u;
inline constexpr uint16_t kPppProtoLcp  = 0xC021u;

uint16_t ppp_fcs16(const uint8_t* data, size_t len) {
    uint16_t fcs = 0xFFFFu;
    for (size_t i = 0; i < len; ++i) {
        fcs ^= data[i];
        for (int b = 0; b < 8; ++b) {
            fcs = (fcs & 1u) ? static_cast<uint16_t>((fcs >> 1) ^ 0x8408u) : static_cast<uint16_t>(fcs >> 1);
        }
    }
    return static_cast<uint16_t>(fcs ^ 0xFFFFu);
}

void serial_write_byte(uint16_t port, uint8_t b) {
    for (int t = 0; t < 10000; ++t) {
        if ((inb(static_cast<uint16_t>(port + 5)) & 0x20u) != 0) break;
    }
    outb(port, b);
}

void send_ppp_escaped(uint16_t port, uint8_t b) {
    if (b < 0x20u || b == 0x7Eu || b == 0x7Du) {
        serial_write_byte(port, 0x7Du);
        serial_write_byte(port, static_cast<uint8_t>(b ^ 0x20u));
    } else {
        serial_write_byte(port, b);
    }
}

void send_ppp_frame_raw(State* state, uint16_t proto, const uint8_t* payload, size_t len) {
    if (!state || !state->modem_detected || len > 1520) return;
    uint8_t raw[1536]{};
    raw[0] = 0xFFu;
    raw[1] = 0x03u;
    raw[2] = static_cast<uint8_t>((proto >> 8) & 0xFFu);
    raw[3] = static_cast<uint8_t>(proto & 0xFFu);
    for (size_t i = 0; i < len; ++i) raw[4 + i] = payload[i];
    const uint16_t fcs = ppp_fcs16(raw, 4 + len);
    raw[4 + len] = static_cast<uint8_t>(fcs & 0xFFu);
    raw[5 + len] = static_cast<uint8_t>((fcs >> 8) & 0xFFu);

    serial_write_byte(state->base_port, 0x7Eu);
    for (size_t i = 0; i < 6 + len; ++i) send_ppp_escaped(state->base_port, raw[i]);
    serial_write_byte(state->base_port, 0x7Eu);
    ++state->ppp_tx_frames;
}

size_t poll_ppp_frame_raw(State* state, uint16_t* out_proto, uint8_t* out_payload, size_t max_len) {
    if (!state || !state->modem_detected || !out_proto || !out_payload) return 0;
    uint8_t buf[1560]{};
    size_t len = 0;
    bool in_frame = false;
    bool esc = false;
    const uint64_t t0 = arch::x86_64::uptime_ms_from_pit();
    while ((arch::x86_64::uptime_ms_from_pit() - t0) < 50u) {
        if ((inb(static_cast<uint16_t>(state->base_port + 5)) & 1u) == 0) {
            asm volatile("pause");
            continue;
        }
        const uint8_t b = inb(state->base_port);
        if (b == 0x7Eu) {
            if (in_frame && len >= 6) break;
            in_frame = true;
            len = 0;
            esc = false;
            continue;
        }
        if (!in_frame) continue;
        if (b == 0x7Du) { esc = true; continue; }
        const uint8_t val = esc ? static_cast<uint8_t>(b ^ 0x20u) : b;
        esc = false;
        if (len < sizeof(buf)) buf[len++] = val;
    }
    if (len < 6) return 0;
    const uint16_t got_fcs = static_cast<uint16_t>(buf[len - 2]) | (static_cast<uint16_t>(buf[len - 1]) << 8);
    if (ppp_fcs16(buf, len - 2) != got_fcs) return 0;

    size_t p_off = 0;
    if (buf[0] == 0xFFu && buf[1] == 0x03u) p_off = 2;
    *out_proto = (static_cast<uint16_t>(buf[p_off]) << 8) | buf[p_off + 1];
    const size_t data_off = p_off + 2;
    const size_t data_len = (len - 2 > data_off) ? (len - 2 - data_off) : 0;
    const size_t take = (data_len < max_len) ? data_len : max_len;
    for (size_t i = 0; i < take; ++i) out_payload[i] = buf[data_off + i];
    ++state->ppp_rx_frames;
    return take;
}

} // namespace

bool dial(State* state, const char* number) {
    if (state == nullptr || !state->modem_detected || number == nullptr) return false;
    const char* prefix = "ATDT";
    for (size_t i = 0; prefix[i] != 0; ++i) serial_write_byte(state->base_port, static_cast<uint8_t>(prefix[i]));
    for (size_t i = 0; number[i] != 0; ++i) serial_write_byte(state->base_port, static_cast<uint8_t>(number[i]));
    serial_write_byte(state->base_port, '\r');
    state->line_connected = true;
    return true;
}

void hangup(State* state) {
    if (state == nullptr || !state->modem_detected) return;
    serial_write_byte(state->base_port, '+');
    serial_write_byte(state->base_port, '+');
    serial_write_byte(state->base_port, '+');
    state->line_connected = false;
    state->dialup_connected = false;
    state->lcp_open = false;
    state->ipcp_open = false;
}

bool negotiate_ppp(State* state, const char* username, const char* password, uint32_t timeout_ms) {
    if (!state || !state->modem_detected) return false;
    if (!state->line_connected) state->line_connected = true;

    uint8_t id = 1;
    // 1. Send LCP Configure-Request (MRU 1500, ACCM 0, Magic 0x54524953)
    const uint8_t lcp_req[] = {
        0x01u, id++, 0x00u, 20u,
        0x01u, 0x04u, 0x05u, 0xDCu,
        0x02u, 0x06u, 0x00u, 0x00u, 0x00u, 0x00u,
        0x05u, 0x06u, 0x54u, 0x52u, 0x49u, 0x53u
    };
    send_ppp_frame_raw(state, kPppProtoLcp, lcp_req, sizeof(lcp_req));

    bool lcp_ack_rx = false;
    bool lcp_ack_tx = false;
    bool pap_sent = false;
    bool ipcp_sent = false;

    const uint64_t t0 = arch::x86_64::uptime_ms_from_pit();
    while ((arch::x86_64::uptime_ms_from_pit() - t0) < timeout_ms) {
        uint16_t proto = 0;
        uint8_t pkt[512]{};
        const size_t n = poll_ppp_frame_raw(state, &proto, pkt, sizeof(pkt));
        if (n < 4) continue;

        const uint8_t code = pkt[0];
        const uint8_t rx_id = pkt[1];
        if (proto == kPppProtoLcp) {
            if (code == 1u) { // Peer Configure-Request -> Configure-Ack
                pkt[0] = 2u;
                send_ppp_frame_raw(state, kPppProtoLcp, pkt, n);
                lcp_ack_tx = true;
            } else if (code == 2u) {
                lcp_ack_rx = true;
            } else if (code == 9u) { // Echo-Request -> Echo-Reply
                pkt[0] = 10u;
                send_ppp_frame_raw(state, kPppProtoLcp, pkt, n);
            }
            if (lcp_ack_rx && lcp_ack_tx) {
                state->lcp_open = true;
                if (!pap_sent && username && username[0] != '\0') {
                    size_t ulen = 0; while (username[ulen] != '\0' && ulen < 32) ++ulen;
                    size_t plen = 0; if (password) while (password[plen] != '\0' && plen < 32) ++plen;
                    uint8_t pap[80]{};
                    const uint16_t tot = static_cast<uint16_t>(6 + ulen + plen);
                    pap[0] = 1u; pap[1] = id++; pap[2] = static_cast<uint8_t>(tot >> 8); pap[3] = static_cast<uint8_t>(tot & 0xFFu);
                    pap[4] = static_cast<uint8_t>(ulen);
                    for (size_t i = 0; i < ulen; ++i) pap[5 + i] = static_cast<uint8_t>(username[i]);
                    pap[5 + ulen] = static_cast<uint8_t>(plen);
                    for (size_t i = 0; i < plen; ++i) pap[6 + ulen + i] = static_cast<uint8_t>(password[i]);
                    send_ppp_frame_raw(state, kPppProtoPap, pap, tot);
                    pap_sent = true;
                }
                if (!ipcp_sent) {
                    const uint8_t ipcp_req[] = {
                        0x01u, id++, 0x00u, 16u,
                        0x03u, 0x06u, state->local_ip[0], state->local_ip[1], state->local_ip[2], state->local_ip[3],
                        0x81u, 0x06u, state->dns_ip[0], state->dns_ip[1], state->dns_ip[2], state->dns_ip[3]
                    };
                    send_ppp_frame_raw(state, kPppProtoIpcp, ipcp_req, sizeof(ipcp_req));
                    ipcp_sent = true;
                }
            }
        } else if (proto == kPppProtoPap && code == 2u) {
            if (!ipcp_sent) {
                const uint8_t ipcp_req[] = {
                    0x01u, id++, 0x00u, 10u,
                    0x03u, 0x06u, state->local_ip[0], state->local_ip[1], state->local_ip[2], state->local_ip[3]
                };
                send_ppp_frame_raw(state, kPppProtoIpcp, ipcp_req, sizeof(ipcp_req));
                ipcp_sent = true;
            }
        } else if (proto == kPppProtoIpcp) {
            if (code == 1u) { // Peer IPCP Configure-Request -> record peer IP + Ack
                for (size_t off = 4; off + 2 <= n;) {
                    const uint8_t opt_len = pkt[off + 1];
                    if (opt_len < 2 || off + opt_len > n) break;
                    if (pkt[off] == 0x03u && opt_len >= 6) {
                        for (int k = 0; k < 4; ++k) state->peer_ip[k] = pkt[off + 2 + k];
                    }
                    off += opt_len;
                }
                pkt[0] = 2u;
                send_ppp_frame_raw(state, kPppProtoIpcp, pkt, n);
            } else if (code == 3u) { // Configure-Nak -> adopt ISP assigned IP/DNS and resend
                for (size_t off = 4; off + 2 <= n;) {
                    const uint8_t opt_len = pkt[off + 1];
                    if (opt_len < 2 || off + opt_len > n) break;
                    if (pkt[off] == 0x03u && opt_len >= 6) {
                        for (int k = 0; k < 4; ++k) state->local_ip[k] = pkt[off + 2 + k];
                    } else if (pkt[off] == 0x81u && opt_len >= 6) {
                        for (int k = 0; k < 4; ++k) state->dns_ip[k] = pkt[off + 2 + k];
                    }
                    off += opt_len;
                }
                const uint8_t ipcp_req[] = {
                    0x01u, static_cast<uint8_t>(rx_id + 1u), 0x00u, 16u,
                    0x03u, 0x06u, state->local_ip[0], state->local_ip[1], state->local_ip[2], state->local_ip[3],
                    0x81u, 0x06u, state->dns_ip[0], state->dns_ip[1], state->dns_ip[2], state->dns_ip[3]
                };
                send_ppp_frame_raw(state, kPppProtoIpcp, ipcp_req, sizeof(ipcp_req));
            } else if (code == 2u) {
                state->ipcp_open = true;
                state->dialup_connected = true;
                return true;
            }
        }
    }
    return state->dialup_connected;
}

bool send_ppp_ip_packet(State* state, const uint8_t* ipv4_pkt, size_t len) {
    if (!state || !state->dialup_connected || !ipv4_pkt || len == 0 || len > 1500) return false;
    send_ppp_frame_raw(state, kPppProtoIp, ipv4_pkt, len);
    return true;
}

size_t receive_ppp_ip_packet(State* state, uint8_t* out_pkt, size_t max_len) {
    if (!state || !state->dialup_connected || !out_pkt || max_len == 0) return 0;
    uint16_t proto = 0;
    const size_t n = poll_ppp_frame_raw(state, &proto, out_pkt, max_len);
    return (proto == kPppProtoIp) ? n : 0;
}

struct Morse { char letter; const char* code; };
static constexpr Morse kMorse[] = {
    {'A', ".-"}, {'B', "-..."}, {'C', "-.-."}, {'D', "-.."}, {'E', "."}, {'F', "..-."}, {'G', "--."}, {'H', "...."}, {'I', ".."}, {'J', ".---"}, {'K', "-.-"}, {'L', ".-.."}, {'M', "--"}, {'N', "-."}, {'O', "---"}, {'P', ".--."}, {'Q', "--.-"}, {'R', ".-."}, {'S', "..."}, {'T', "-"}, {'U', "..-"}, {'V', "...-"}, {'W', ".--"}, {'X', "-..-"}, {'Y', "-.--"}, {'Z', "--.."}, {'0', "-----"}, {'1', ".----"}, {'2', "..---"}, {'3', "...--"}, {'4', "....-"}, {'5', "....."}, {'6', "-...."}, {'7', "--..."}, {'8', "---.."}, {'9', "----."}
};

static bool same(const char* left, const char* right) {
    size_t i = 0;
    while (left[i] != 0 && left[i] == right[i]) ++i;
    return left[i] == 0 && right[i] == 0;
}

size_t encode_morse(const char* text, char* output, size_t capacity) {
    size_t written = 0;
    for (size_t i = 0; text != nullptr && text[i] != 0; ++i) {
        if (text[i] == ' ') { if (written + 3 < capacity) { output[written++] = '/'; output[written++] = ' '; } continue; }
        char upper = text[i] >= 'a' && text[i] <= 'z' ? static_cast<char>(text[i] - 32) : text[i];
        for (const Morse& item : kMorse) if (item.letter == upper) {
            for (size_t j = 0; item.code[j] != 0 && written + 1 < capacity; ++j) output[written++] = item.code[j];
            if (written + 1 < capacity) output[written++] = ' ';
            break;
        }
    }
    if (capacity != 0) output[written < capacity ? written : capacity - 1] = 0;
    return written;
}

bool send_morse(State* state, const char* text) {
    if (state == nullptr || !state->line_connected || text == nullptr) return false;
    char encoded[512];
    encode_morse(text, encoded, sizeof(encoded));
    for (size_t i = 0; encoded[i] != 0; ++i) outb(state->base_port, static_cast<uint8_t>(encoded[i]));
    outb(state->base_port, '\r');
    return true;
}

size_t receive_morse(State* state, char* output, size_t capacity) {
    if (state == nullptr || !state->line_connected || output == nullptr || capacity == 0) return 0;
    size_t count = 0;
    while ((inb(static_cast<uint16_t>(state->base_port + 5)) & 1) != 0 && count + 1 < capacity) {
        output[count++] = static_cast<char>(inb(state->base_port));
    }
    output[count] = 0;
    char decoded[512];
    decode_morse(output, decoded, sizeof(decoded));
    size_t decoded_length = 0;
    while (decoded[decoded_length] != 0 && decoded_length + 1 < capacity) { output[decoded_length] = decoded[decoded_length]; ++decoded_length; }
    output[decoded_length] = 0;
    return decoded_length;
}

size_t decode_morse(const char* code, char* output, size_t capacity) {
    size_t written = 0;
    size_t start = 0;
    for (size_t i = 0; ; ++i) {
        if (code[i] != ' ' && code[i] != '/' && code[i] != 0) continue;
        char token[8]; size_t length = i - start;
        if (length >= sizeof(token)) length = sizeof(token) - 1;
        for (size_t j = 0; j < length; ++j) token[j] = code[start + j]; token[length] = 0;
        if (length == 0 && code[i] == 0) break;
        if (code[i] == '/') { if (written + 1 < capacity) output[written++] = ' '; start = i + 1; continue; }
        for (const Morse& item : kMorse) if (same(item.code, token)) { if (written + 1 < capacity) output[written++] = item.letter; break; }
        start = i + 1;
        if (code[i] == 0) break;
    }
    if (capacity != 0) output[written < capacity ? written : capacity - 1] = 0;
    return written;
}

size_t decode_analog_samples(const int16_t* pcm_samples,
                             size_t sample_count,
                             uint32_t sample_rate_hz,
                             char* out_morse,
                             size_t morse_cap,
                             char* out_text,
                             size_t text_cap) {
    if (!pcm_samples || sample_count == 0 || sample_rate_hz == 0) return 0;
    if (out_morse && morse_cap > 0) out_morse[0] = '\0';
    if (out_text && text_cap > 0) out_text[0] = '\0';

    // Window into ~10 ms energy buckets (fixed-point integer arithmetic)
    size_t win = sample_rate_hz / 100u;
    if (win < 8u) win = 8u;
    const size_t total_buckets = sample_count / win;
    if (total_buckets == 0) return 0;

    static constexpr size_t kMaxBuckets = 512;
    const size_t nb = (total_buckets < kMaxBuckets) ? total_buckets : kMaxBuckets;
    uint32_t energy[kMaxBuckets]{};
    uint32_t max_e = 0;
    uint32_t min_e = 0xFFFFFFFFu;

    for (size_t b = 0; b < nb; ++b) {
        uint64_t sum = 0;
        for (size_t k = 0; k < win; ++k) {
            const int32_t s = pcm_samples[b * win + k];
            sum += static_cast<uint64_t>(s < 0 ? -s : s);
        }
        const uint32_t avg = static_cast<uint32_t>(sum / win);
        energy[b] = avg;
        if (avg > max_e) max_e = avg;
        if (avg < min_e) min_e = avg;
    }
    if (max_e <= min_e + 200u) return 0; // Silence / noise floor

    const uint32_t thresh = min_e + ((max_e - min_e) * 45u) / 100u;
    bool marks[kMaxBuckets]{};
    for (size_t b = 0; b < nb; ++b) marks[b] = (energy[b] >= thresh);

    // Measure shortest non-trivial mark run to adaptively estimate dot length
    uint32_t min_mark = 0xFFFFFFFFu;
    for (size_t b = 0; b < nb;) {
        if (!marks[b]) { ++b; continue; }
        uint32_t run = 0;
        while (b < nb && marks[b]) { ++run; ++b; }
        if (run >= 2 && run < min_mark) min_mark = run;
    }
    if (min_mark == 0xFFFFFFFFu) min_mark = 3;
    const uint32_t dash_thresh = min_mark * 2u;
    const uint32_t char_gap = min_mark * 2u;
    const uint32_t word_gap = min_mark * 5u;

    char local_morse[512]{};
    size_t mpos = 0;
    bool seen_mark = false;
    for (size_t b = 0; b < nb;) {
        if (marks[b]) {
            uint32_t run = 0;
            while (b < nb && marks[b]) { ++run; ++b; }
            if (mpos + 2 < sizeof(local_morse)) {
                local_morse[mpos++] = (run >= dash_thresh) ? '-' : '.';
            }
            seen_mark = true;
        } else {
            uint32_t gap = 0;
            while (b < nb && !marks[b]) { ++gap; ++b; }
            if (!seen_mark || b >= nb) continue;
            if (gap >= word_gap) {
                if (mpos + 3 < sizeof(local_morse)) {
                    local_morse[mpos++] = ' ';
                    local_morse[mpos++] = '/';
                    local_morse[mpos++] = ' ';
                }
            } else if (gap >= char_gap) {
                if (mpos + 2 < sizeof(local_morse)) local_morse[mpos++] = ' ';
            }
        }
    }
    local_morse[mpos] = '\0';

    if (out_morse && morse_cap > 0) {
        size_t i = 0;
        while (local_morse[i] != '\0' && i + 1 < morse_cap) { out_morse[i] = local_morse[i]; ++i; }
        out_morse[i] = '\0';
    }
    if (out_text && text_cap > 0) {
        return decode_morse(local_morse, out_text, text_cap);
    }
    return mpos;
}

}
