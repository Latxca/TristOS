// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "tls.hpp"
#include "arch/x86_64/idt.hpp"
#include "c_runtime.h"
#include "certs.hpp"
#include "codecs.hpp"
#include "crypto.hpp"

namespace trist::tls {
namespace {

using Fe = int64_t[16];

void fe_set(Fe o, int64_t v) {
    o[0] = v;
    for (int i = 1; i < 16; ++i) o[i] = 0;
}

void fe_copy(Fe o, const Fe a) {
    for (int i = 0; i < 16; ++i) o[i] = a[i];
}

void fe_add(Fe o, const Fe a, const Fe b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] + b[i];
}

void fe_sub(Fe o, const Fe a, const Fe b) {
    for (int i = 0; i < 16; ++i) o[i] = a[i] - b[i];
}

void fe_cswap(Fe a, Fe b, int64_t swap_bit) {
    const int64_t mask = -swap_bit;
    for (int i = 0; i < 16; ++i) {
        const int64_t x = mask & (a[i] ^ b[i]);
        a[i] ^= x;
        b[i] ^= x;
    }
}

void fe_carry(Fe o) {
    for (int i = 0; i < 16; ++i) {
        o[i] += (1LL << 16);
        const int64_t c = o[i] >> 16;
        o[(i + 1) & 15] += c - 1 + ((i == 15) ? 37 * (c - 1) : 0);
        o[i] -= c << 16;
    }
}

void fe_mul(Fe o, const Fe a, const Fe b) {
    int64_t t[31]{};
    for (int i = 0; i < 16; ++i) {
        for (int j = 0; j < 16; ++j) t[i + j] += a[i] * b[j];
    }
    for (int i = 0; i < 15; ++i) t[i] += 38 * t[i + 16];
    for (int i = 0; i < 16; ++i) o[i] = t[i];
    fe_carry(o);
    fe_carry(o);
}

void fe_sq(Fe o, const Fe a) {
    fe_mul(o, a, a);
}

void fe_inv(Fe o, const Fe a) {
    Fe c;
    fe_copy(c, a);
    for (int i = 253; i >= 0; --i) {
        fe_sq(c, c);
        if (i != 2 && i != 4) fe_mul(c, c, a);
    }
    fe_copy(o, c);
}

void fe_unpack(Fe o, const uint8_t in[32]) {
    for (int i = 0; i < 16; ++i) {
        o[i] = static_cast<int64_t>(in[2 * i]) | (static_cast<int64_t>(in[2 * i + 1]) << 8);
    }
    o[15] &= 0x7FFF;
}

void fe_pack(uint8_t out[32], const Fe n) {
    Fe t, m;
    fe_copy(t, n);
    fe_carry(t);
    fe_carry(t);
    fe_carry(t);
    for (int j = 0; j < 2; ++j) {
        m[0] = t[0] - 0xFFED;
        for (int i = 1; i < 15; ++i) {
            m[i] = t[i] - 0xFFFF - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xFFFF;
        }
        m[15] = t[15] - 0x7FFF - ((m[14] >> 16) & 1);
        const int64_t b = (m[15] >> 16) & 1;
        m[14] &= 0xFFFF;
        fe_cswap(t, m, 1 - b);
    }
    for (int i = 0; i < 16; ++i) {
        out[2 * i] = static_cast<uint8_t>(t[i] & 0xFF);
        out[2 * i + 1] = static_cast<uint8_t>((t[i] >> 8) & 0xFF);
    }
}

uint32_t ld32_le(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

void st64_le(uint8_t* p, uint64_t v) {
    for (int i = 0; i < 8; ++i) p[i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFFu);
}

uint16_t rd16_be(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

size_t cstr_len(const char* s) {
    size_t n = 0;
    if (s) while (s[n] != '\0') ++n;
    return n;
}

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

void make_record_nonce(const uint8_t iv[12], uint64_t seq, uint8_t out_nonce[12]) {
    for (int i = 0; i < 12; ++i) out_nonce[i] = iv[i];
    for (int i = 0; i < 8; ++i) {
        out_nonce[11 - i] ^= static_cast<uint8_t>((seq >> (8 * i)) & 0xFFu);
    }
}

} // namespace

void x25519(uint8_t out_shared[32], const uint8_t scalar[32], const uint8_t u_coord[32]) {
    uint8_t k[32]{};
    for (int i = 0; i < 32; ++i) k[i] = scalar[i];
    k[0] &= 248u;
    k[31] = static_cast<uint8_t>((k[31] & 127u) | 64u);

    Fe x1, x2, z2, x3, z3, tmp0, tmp1;
    Fe a24;
    fe_unpack(x1, u_coord);
    fe_set(x2, 1);
    fe_set(z2, 0);
    fe_copy(x3, x1);
    fe_set(z3, 1);
    fe_set(a24, 0);
    a24[0] = 0xDB41;
    a24[1] = 1; // 121665 = 0x1DB41

    int64_t swap = 0;
    for (int pos = 254; pos >= 0; --pos) {
        const int64_t bit = (k[pos >> 3] >> (pos & 7)) & 1;
        swap ^= bit;
        fe_cswap(x2, x3, swap);
        fe_cswap(z2, z3, swap);
        swap = bit;

        fe_sub(tmp0, x3, z3);
        fe_sub(tmp1, x2, z2);
        fe_add(x2, x2, z2);
        fe_add(z2, x3, z3);
        fe_mul(z3, tmp0, x2);
        fe_mul(z2, z2, tmp1);
        fe_sq(tmp0, tmp1);
        fe_sq(tmp1, x2);
        fe_add(x3, z3, z2);
        fe_sub(z2, z3, z2);
        fe_mul(x2, tmp1, tmp0);
        fe_sub(tmp1, tmp1, tmp0);
        fe_sq(z2, z2);
        fe_mul(z3, tmp1, a24);
        fe_sq(x3, x3);
        fe_add(tmp0, tmp0, z3);
        fe_mul(z3, x1, z2);
        fe_mul(z2, tmp1, tmp0);
    }
    fe_cswap(x2, x3, swap);
    fe_cswap(z2, z3, swap);
    fe_inv(z2, z2);
    fe_mul(x2, x2, z2);
    fe_pack(out_shared, x2);
    crypto::secure_zero(k, sizeof(k));
}

void hkdf_extract(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len, uint8_t out_prk[32]) {
    uint8_t zero_salt[32]{};
    if (!salt || salt_len == 0) { salt = zero_salt; salt_len = 32; }
    trist_hmac_sha256(salt, salt_len, ikm ? ikm : zero_salt, ikm ? ikm_len : 0, out_prk);
}

void hkdf_expand_label(const uint8_t secret[32],
                       const char* label,
                       const uint8_t* ctx,
                       size_t ctx_len,
                       uint8_t* out,
                       size_t out_len) {
    // RFC 8446 HkdfLabel = { uint16 length; opaque label<7..255>="tls13 "+label; opaque context<0..255>; }
    const size_t lbl_len = cstr_len(label);
    const size_t full_lbl = 6u + lbl_len;
    uint8_t info[300]{};
    size_t pos = 0;
    info[pos++] = static_cast<uint8_t>((out_len >> 8) & 0xFFu);
    info[pos++] = static_cast<uint8_t>(out_len & 0xFFu);
    info[pos++] = static_cast<uint8_t>(full_lbl);
    static constexpr char kPrefix[] = "tls13 ";
    for (int i = 0; i < 6; ++i) info[pos++] = static_cast<uint8_t>(kPrefix[i]);
    for (size_t i = 0; i < lbl_len && pos + 2 < sizeof(info); ++i) info[pos++] = static_cast<uint8_t>(label[i]);
    const size_t clen = (ctx && ctx_len < 128) ? ctx_len : 0;
    info[pos++] = static_cast<uint8_t>(clen);
    for (size_t i = 0; i < clen && pos + 1 < sizeof(info); ++i) info[pos++] = ctx[i];

    uint8_t prev[32]{};
    size_t prev_len = 0;
    size_t done = 0;
    uint8_t ctr = 1;
    while (done < out_len) {
        uint8_t t_in[360]{};
        size_t ti = 0;
        for (size_t i = 0; i < prev_len; ++i) t_in[ti++] = prev[i];
        for (size_t i = 0; i < pos; ++i) t_in[ti++] = info[i];
        t_in[ti++] = ctr++;
        trist_hmac_sha256(secret, 32, t_in, ti, prev);
        prev_len = 32;
        const size_t take = (out_len - done < 32) ? (out_len - done) : 32;
        for (size_t i = 0; i < take; ++i) out[done + i] = prev[i];
        done += take;
    }
    crypto::secure_zero(prev, sizeof(prev));
}

void poly1305_mac(const uint8_t key32[32], const uint8_t* msg, size_t len, uint8_t out_tag[16]) {
    uint32_t r0 = ld32_le(key32 + 0) & 0x3FFFFFFu;
    uint32_t r1 = (ld32_le(key32 + 3) >> 2) & 0x3FFFF03u;
    uint32_t r2 = (ld32_le(key32 + 6) >> 4) & 0x3FFC0FFu;
    uint32_t r3 = (ld32_le(key32 + 9) >> 6) & 0x3F03FFFu;
    uint32_t r4 = (ld32_le(key32 + 12) >> 8) & 0x00FFFFFu;

    uint32_t s1 = r1 * 5u, s2 = r2 * 5u, s3 = r3 * 5u, s4 = r4 * 5u;
    uint32_t h0 = 0, h1 = 0, h2 = 0, h3 = 0, h4 = 0;

    size_t pos = 0;
    while (pos < len) {
        uint8_t blk[17]{};
        const size_t take = (len - pos < 16u) ? (len - pos) : 16u;
        for (size_t i = 0; i < take; ++i) blk[i] = msg[pos + i];
        blk[take] = 1u;
        pos += take;

        h0 += ld32_le(blk + 0) & 0x3FFFFFFu;
        h1 += (ld32_le(blk + 3) >> 2) & 0x3FFFFFFu;
        h2 += (ld32_le(blk + 6) >> 4) & 0x3FFFFFFu;
        h3 += (ld32_le(blk + 9) >> 6) & 0x3FFFFFFu;
        h4 += (ld32_le(blk + 12) >> 8) | (static_cast<uint32_t>(blk[16]) << 24);

        const uint64_t d0 = static_cast<uint64_t>(h0) * r0 + static_cast<uint64_t>(h1) * s4 +
                            static_cast<uint64_t>(h2) * s3 + static_cast<uint64_t>(h3) * s2 +
                            static_cast<uint64_t>(h4) * s1;
        const uint64_t d1 = static_cast<uint64_t>(h0) * r1 + static_cast<uint64_t>(h1) * r0 +
                            static_cast<uint64_t>(h2) * s4 + static_cast<uint64_t>(h3) * s3 +
                            static_cast<uint64_t>(h4) * s2;
        const uint64_t d2 = static_cast<uint64_t>(h0) * r2 + static_cast<uint64_t>(h1) * r1 +
                            static_cast<uint64_t>(h2) * r0 + static_cast<uint64_t>(h3) * s4 +
                            static_cast<uint64_t>(h4) * s3;
        const uint64_t d3 = static_cast<uint64_t>(h0) * r3 + static_cast<uint64_t>(h1) * r2 +
                            static_cast<uint64_t>(h2) * r1 + static_cast<uint64_t>(h3) * r0 +
                            static_cast<uint64_t>(h4) * s4;
        const uint64_t d4 = static_cast<uint64_t>(h0) * r4 + static_cast<uint64_t>(h1) * r3 +
                            static_cast<uint64_t>(h2) * r2 + static_cast<uint64_t>(h3) * r1 +
                            static_cast<uint64_t>(h4) * r0;

        uint32_t c = static_cast<uint32_t>(d0 >> 26); h0 = static_cast<uint32_t>(d0) & 0x3FFFFFFu;
        const uint64_t t1 = d1 + c; c = static_cast<uint32_t>(t1 >> 26); h1 = static_cast<uint32_t>(t1) & 0x3FFFFFFu;
        const uint64_t t2 = d2 + c; c = static_cast<uint32_t>(t2 >> 26); h2 = static_cast<uint32_t>(t2) & 0x3FFFFFFu;
        const uint64_t t3 = d3 + c; c = static_cast<uint32_t>(t3 >> 26); h3 = static_cast<uint32_t>(t3) & 0x3FFFFFFu;
        const uint64_t t4 = d4 + c; c = static_cast<uint32_t>(t4 >> 26); h4 = static_cast<uint32_t>(t4) & 0x3FFFFFFu;
        h0 += c * 5u;
        c = h0 >> 26; h0 &= 0x3FFFFFFu; h1 += c;
    }

    uint32_t g0 = h0 + 5u; uint32_t c = g0 >> 26; g0 &= 0x3FFFFFFu;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3FFFFFFu;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3FFFFFFu;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3FFFFFFu;
    uint32_t g4 = h4 + c - (1u << 26);

    const uint32_t mask = (g4 >> 31) - 1u;
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    const uint32_t nmask = ~mask;
    h0 = (h0 & nmask) | g0; h1 = (h1 & nmask) | g1;
    h2 = (h2 & nmask) | g2; h3 = (h3 & nmask) | g3; h4 = (h4 & nmask) | g4;

    uint64_t f0 = (h0 | (h1 << 26)) + static_cast<uint64_t>(ld32_le(key32 + 16));
    uint64_t f1 = ((h1 >> 6) | (h2 << 20)) + static_cast<uint64_t>(ld32_le(key32 + 20)) + (f0 >> 32);
    uint64_t f2 = ((h2 >> 12) | (h3 << 14)) + static_cast<uint64_t>(ld32_le(key32 + 24)) + (f1 >> 32);
    uint64_t f3 = ((h3 >> 18) | (h4 << 8)) + static_cast<uint64_t>(ld32_le(key32 + 28)) + (f2 >> 32);

    const uint32_t w[4] = {
        static_cast<uint32_t>(f0), static_cast<uint32_t>(f1),
        static_cast<uint32_t>(f2), static_cast<uint32_t>(f3)
    };
    for (int i = 0; i < 4; ++i) {
        out_tag[i * 4 + 0] = static_cast<uint8_t>(w[i] & 0xFFu);
        out_tag[i * 4 + 1] = static_cast<uint8_t>((w[i] >> 8) & 0xFFu);
        out_tag[i * 4 + 2] = static_cast<uint8_t>((w[i] >> 16) & 0xFFu);
        out_tag[i * 4 + 3] = static_cast<uint8_t>((w[i] >> 24) & 0xFFu);
    }
}

namespace {

void build_poly_aad_mac(const uint8_t poly_key[32],
                        const uint8_t* aad,
                        size_t aad_len,
                        const uint8_t* ct,
                        size_t len,
                        uint8_t out_tag[16]) {
    static uint8_t mac_buf[8400]{};
    size_t pos = 0;
    for (size_t i = 0; i < aad_len && pos < sizeof(mac_buf) - 32; ++i) mac_buf[pos++] = aad[i];
    while ((pos % 16u) != 0 && pos < sizeof(mac_buf) - 32) mac_buf[pos++] = 0;
    for (size_t i = 0; i < len && pos < sizeof(mac_buf) - 32; ++i) mac_buf[pos++] = ct[i];
    while ((pos % 16u) != 0 && pos < sizeof(mac_buf) - 16) mac_buf[pos++] = 0;
    st64_le(mac_buf + pos, aad_len); pos += 8;
    st64_le(mac_buf + pos, len); pos += 8;
    poly1305_mac(poly_key, mac_buf, pos, out_tag);
    crypto::secure_zero(mac_buf, pos);
}

} // namespace

void chacha20_poly1305_seal(const uint8_t key[32],
                            const uint8_t nonce[12],
                            const uint8_t* aad,
                            size_t aad_len,
                            const uint8_t* pt,
                            size_t len,
                            uint8_t* ct,
                            uint8_t tag[16]) {
    uint8_t otk[64]{};
    crypto::ChaCha20 ch{};
    ch.init(key, 0, nonce);
    ch.crypt(otk, sizeof(otk));
    for (size_t i = 0; i < len; ++i) ct[i] = pt[i];
    ch.init(key, 1, nonce);
    ch.crypt(ct, len);
    ch.wipe();
    build_poly_aad_mac(otk, aad, aad_len, ct, len, tag);
    crypto::secure_zero(otk, sizeof(otk));
}

bool chacha20_poly1305_open(const uint8_t key[32],
                            const uint8_t nonce[12],
                            const uint8_t* aad,
                            size_t aad_len,
                            const uint8_t* ct,
                            size_t len,
                            const uint8_t tag[16],
                            uint8_t* pt) {
    uint8_t otk[64]{};
    crypto::ChaCha20 ch{};
    ch.init(key, 0, nonce);
    ch.crypt(otk, sizeof(otk));

    uint8_t calc[16]{};
    build_poly_aad_mac(otk, aad, aad_len, ct, len, calc);
    crypto::secure_zero(otk, sizeof(otk));
    if (!crypto::constant_time_eq(calc, tag, 16)) {
        ch.wipe();
        return false;
    }

    for (size_t i = 0; i < len; ++i) pt[i] = ct[i];
    ch.init(key, 1, nonce);
    ch.crypt(pt, len);
    ch.wipe();
    return true;
}

Status https_get(net::Ipv4Address server_ip,
                 uint16_t port,
                 const char* hostname,
                 const char* path,
                 char* out_response,
                 size_t out_cap,
                 size_t* out_len,
                 HandshakeSummary* out_summary) {
    if (out_len) *out_len = 0;
    if (out_summary) *out_summary = HandshakeSummary{};
    if (!out_response || out_cap < 4 || !hostname || hostname[0] == '\0') return Status::InvalidArg;

    if (!net::tcp_connect(server_ip, port)) return Status::ConnectFailed;

    // 1. Ephemeral X25519 keypair + client_random
    uint8_t priv_key[32]{};
    uint8_t pub_key[32]{};
    uint8_t base_u[32]{};
    base_u[0] = 9u;
    uint64_t rng = arch::x86_64::uptime_ms_from_pit() ^ 0xA55A1337BEEFULL;
    for (int i = 0; i < 32; ++i) priv_key[i] = static_cast<uint8_t>(trist_c_xorshift64(&rng) & 0xFFu);
    x25519(pub_key, priv_key, base_u);

    // 2. Construct TLS 1.3 ClientHello (TLS_CHACHA20_POLY1305_SHA256)
    static uint8_t pkt[1024]{};
    size_t pos = 9; // reserve 5B record header + 4B handshake header

    pkt[pos++] = 0x03; pkt[pos++] = 0x03; // legacy_version TLS 1.2
    for (int i = 0; i < 32; ++i) pkt[pos++] = static_cast<uint8_t>(trist_c_xorshift64(&rng) & 0xFFu);
    pkt[pos++] = 0; // legacy_session_id len = 0
    pkt[pos++] = 0; pkt[pos++] = 2;
    pkt[pos++] = 0x13; pkt[pos++] = 0x03; // TLS_CHACHA20_POLY1305_SHA256
    pkt[pos++] = 1; pkt[pos++] = 0;       // compression null

    const size_t ext_len_pos = pos;
    pos += 2;

    const size_t hlen = cstr_len(hostname);
    // Extension 0: SNI
    pkt[pos++] = 0; pkt[pos++] = 0;
    const uint16_t sni_ext_len = static_cast<uint16_t>(5 + hlen);
    pkt[pos++] = static_cast<uint8_t>(sni_ext_len >> 8); pkt[pos++] = static_cast<uint8_t>(sni_ext_len);
    const uint16_t sni_list_len = static_cast<uint16_t>(3 + hlen);
    pkt[pos++] = static_cast<uint8_t>(sni_list_len >> 8); pkt[pos++] = static_cast<uint8_t>(sni_list_len);
    pkt[pos++] = 0; // host_name
    pkt[pos++] = static_cast<uint8_t>(hlen >> 8); pkt[pos++] = static_cast<uint8_t>(hlen);
    for (size_t i = 0; i < hlen; ++i) pkt[pos++] = static_cast<uint8_t>(hostname[i]);

    // Extension 10: supported_groups (x25519 = 0x001D)
    pkt[pos++] = 0x00; pkt[pos++] = 0x0A; pkt[pos++] = 0x00; pkt[pos++] = 0x04;
    pkt[pos++] = 0x00; pkt[pos++] = 0x02; pkt[pos++] = 0x00; pkt[pos++] = 0x1D;

    // Extension 13: signature_algorithms
    pkt[pos++] = 0x00; pkt[pos++] = 0x0D; pkt[pos++] = 0x00; pkt[pos++] = 0x06;
    pkt[pos++] = 0x00; pkt[pos++] = 0x04;
    pkt[pos++] = 0x04; pkt[pos++] = 0x03; // ecdsa_secp256r1_sha256
    pkt[pos++] = 0x08; pkt[pos++] = 0x04; // rsa_pss_rsae_sha256

    // Extension 43: supported_versions (TLS 1.3 = 0x0304)
    pkt[pos++] = 0x00; pkt[pos++] = 0x2B; pkt[pos++] = 0x00; pkt[pos++] = 0x03;
    pkt[pos++] = 0x02; pkt[pos++] = 0x03; pkt[pos++] = 0x04;

    // Extension 51: key_share (X25519 pub_key)
    pkt[pos++] = 0x00; pkt[pos++] = 0x33; pkt[pos++] = 0x00; pkt[pos++] = 38;
    pkt[pos++] = 0x00; pkt[pos++] = 36;
    pkt[pos++] = 0x00; pkt[pos++] = 0x1D;
    pkt[pos++] = 0x00; pkt[pos++] = 32;
    for (int i = 0; i < 32; ++i) pkt[pos++] = pub_key[i];

    const uint16_t ext_len = static_cast<uint16_t>(pos - ext_len_pos - 2);
    pkt[ext_len_pos] = static_cast<uint8_t>(ext_len >> 8);
    pkt[ext_len_pos + 1] = static_cast<uint8_t>(ext_len);

    const uint32_t hs_len = static_cast<uint32_t>(pos - 9);
    pkt[5] = 1; // ClientHello
    pkt[6] = static_cast<uint8_t>((hs_len >> 16) & 0xFFu);
    pkt[7] = static_cast<uint8_t>((hs_len >> 8) & 0xFFu);
    pkt[8] = static_cast<uint8_t>(hs_len & 0xFFu);

    const uint16_t rec_len = static_cast<uint16_t>(pos - 5);
    pkt[0] = 22; pkt[1] = 0x03; pkt[2] = 0x01;
    pkt[3] = static_cast<uint8_t>(rec_len >> 8);
    pkt[4] = static_cast<uint8_t>(rec_len);

    if (!net::tcp_send(pkt, pos)) {
        net::tcp_close();
        crypto::secure_zero(priv_key, sizeof(priv_key));
        return Status::HandshakeFailed;
    }

    // 3. Receive ServerHello record
    static uint8_t rx[4096]{};
    const size_t rx_n = net::tcp_recv(rx, sizeof(rx), 2500);
    if (rx_n < 44 || rx[0] != 22 || rx[5] != 2) {
        net::tcp_close();
        crypto::secure_zero(priv_key, sizeof(priv_key));
        return Status::HandshakeFailed;
    }

    // Parse ServerHello cipher suite & X25519 key_share
    size_t off = 43; // after type/len + version(2) + random(32)
    if (off >= rx_n) { net::tcp_close(); crypto::secure_zero(priv_key, 32); return Status::HandshakeFailed; }
    const uint8_t sid_len = rx[off++];
    off += sid_len;
    if (off + 5 > rx_n) { net::tcp_close(); crypto::secure_zero(priv_key, 32); return Status::HandshakeFailed; }
    const uint16_t cipher = rd16_be(rx + off); off += 2;
    ++off; // compression method
    const uint16_t sh_ext_len = rd16_be(rx + off); off += 2;

    uint8_t peer_pub[32]{};
    bool has_peer_share = false;
    const size_t ext_end = (off + sh_ext_len <= rx_n) ? (off + sh_ext_len) : rx_n;
    while (off + 4 <= ext_end) {
        const uint16_t etype = rd16_be(rx + off);
        const uint16_t elen = rd16_be(rx + off + 2);
        off += 4;
        if (off + elen > ext_end) break;
        if (etype == 0x0033u && elen >= 36 && rd16_be(rx + off) == 0x001Du && rd16_be(rx + off + 2) == 32) {
            for (int i = 0; i < 32; ++i) peer_pub[i] = rx[off + 4 + i];
            has_peer_share = true;
        }
        off += elen;
    }

    if (out_summary) {
        out_summary->tls_version = 0x0304u;
        out_summary->cipher_suite = cipher;
    }
    if (cipher != 0x1303u || !has_peer_share) {
        net::tcp_close();
        crypto::secure_zero(priv_key, 32);
        return Status::UnsupportedCipher;
    }

    // 4. Derive TLS 1.3 handshake & application key schedule
    uint8_t shared[32]{};
    x25519(shared, priv_key, peer_pub);
    crypto::secure_zero(priv_key, sizeof(priv_key));

    const uint16_t sh_rec_len = rd16_be(rx + 3);
    const size_t sh_total = 5u + sh_rec_len;
    uint8_t transcript[2048]{};
    size_t tr_len = 0;
    for (size_t i = 5; i < pos && tr_len < sizeof(transcript); ++i) transcript[tr_len++] = pkt[i];
    for (size_t i = 5; i < sh_total && i < rx_n && tr_len < sizeof(transcript); ++i) transcript[tr_len++] = rx[i];

    uint8_t tr_hash[32]{};
    trist_sha256(transcript, tr_len, tr_hash);

    uint8_t zeros32[32]{};
    uint8_t early_secret[32]{}, empty_hash[32]{}, derived[32]{}, hs_secret[32]{};
    hkdf_extract(nullptr, 0, zeros32, 32, early_secret);
    trist_sha256(zeros32, 0, empty_hash);
    hkdf_expand_label(early_secret, "derived", empty_hash, 32, derived, 32);
    hkdf_extract(derived, 32, shared, 32, hs_secret);
    crypto::secure_zero(shared, sizeof(shared));

    uint8_t s_hs_secret[32]{}, c_hs_secret[32]{}, s_hs_key[32]{}, s_hs_iv[12]{}, c_hs_key[32]{}, c_hs_iv[12]{};
    hkdf_expand_label(hs_secret, "s hs traffic", tr_hash, 32, s_hs_secret, 32);
    hkdf_expand_label(hs_secret, "c hs traffic", tr_hash, 32, c_hs_secret, 32);
    hkdf_expand_label(s_hs_secret, "key", nullptr, 0, s_hs_key, 32);
    hkdf_expand_label(s_hs_secret, "iv", nullptr, 0, s_hs_iv, 12);
    hkdf_expand_label(c_hs_secret, "key", nullptr, 0, c_hs_key, 32);
    hkdf_expand_label(c_hs_secret, "iv", nullptr, 0, c_hs_iv, 12);

    uint64_t s_hs_seq = 0;
    uint8_t dec[2048]{};
    certs::Store cstore{};
    certs::initialize(&cstore);
    bool seen_finished = false;

    size_t scan = sh_total;
    for (int rounds = 0; rounds < 6 && !seen_finished; ++rounds) {
        while (scan + 5 <= rx_n) {
            const uint8_t ctype = rx[scan];
            const uint16_t rlen = rd16_be(rx + scan + 3);
            if (scan + 5 + rlen > rx_n) break;
            if (ctype == 20) { scan += 5 + rlen; continue; } // ChangeCipherSpec
            if (ctype == 23 && rlen > 17 && rlen <= sizeof(dec)) {
                uint8_t nonce[12]{};
                make_record_nonce(s_hs_iv, s_hs_seq++, nonce);
                if (!chacha20_poly1305_open(s_hs_key, nonce, rx + scan, 5,
                                            rx + scan + 5, rlen - 16, rx + scan + 5 + rlen - 16, dec)) {
                    net::tcp_close();
                    return Status::DecryptFailed;
                }
                size_t pt_len = rlen - 16;
                while (pt_len > 0 && dec[pt_len - 1] == 0) --pt_len;
                if (pt_len > 0 && dec[pt_len - 1] == 22) {
                    const size_t msg_len = pt_len - 1;
                    for (size_t i = 0; i < msg_len && tr_len < sizeof(transcript); ++i) transcript[tr_len++] = dec[i];
                    if (msg_len >= 4 && dec[0] == 11) { // Certificate
                        if (msg_len > 14 && out_summary) {
                            out_summary->cert_seen = true;
                            TristX509Info xinfo{};
                            // Inspect first DER cert blob inside Certificate entry
                            const size_t cert_start = 8;
                            if (cert_start + 3 < msg_len) {
                                const uint32_t clen = (static_cast<uint32_t>(dec[cert_start]) << 16) |
                                                      (static_cast<uint32_t>(dec[cert_start + 1]) << 8) |
                                                      dec[cert_start + 2];
                                if (clen > 0 && cert_start + 3 + clen <= msg_len &&
                                    trist_x509_inspect_der(dec + cert_start + 3, clen, &xinfo) == 0 && xinfo.valid) {
                                    cstr_copy(out_summary->cert_subject, sizeof(out_summary->cert_subject), xinfo.subject_cn);
                                    cstr_copy(out_summary->cert_issuer, sizeof(out_summary->cert_issuer), xinfo.issuer_cn);
                                    out_summary->cert_trusted = (certs::find(&cstore, xinfo.issuer_cn) != nullptr) ||
                                                                (certs::find(&cstore, xinfo.subject_cn) != nullptr);
                                }
                            }
                        }
                    } else if (msg_len >= 4 && dec[0] == 20) {
                        seen_finished = true;
                    }
                }
            }
            scan += 5 + rlen;
        }
        if (!seen_finished) {
            const size_t more = net::tcp_recv(rx, sizeof(rx), 1500);
            if (more == 0) break;
            scan = 0;
        }
    }

    if (!seen_finished) {
        net::tcp_close();
        return Status::HandshakeFailed;
    }

    // Derive Application Traffic Keys & send Client Finished + encrypted HTTP GET
    uint8_t hs_tr_hash[32]{};
    trist_sha256(transcript, tr_len, hs_tr_hash);

    uint8_t fin_key[32]{}, fin_verify[32]{};
    hkdf_expand_label(c_hs_secret, "finished", nullptr, 0, fin_key, 32);
    trist_hmac_sha256(fin_key, 32, hs_tr_hash, 32, fin_verify);

    uint8_t fin_pt[37]{};
    fin_pt[0] = 20; fin_pt[1] = 0; fin_pt[2] = 0; fin_pt[3] = 32;
    for (int i = 0; i < 32; ++i) fin_pt[4 + i] = fin_verify[i];
    fin_pt[36] = 22; // inner ContentType = handshake

    uint8_t fin_rec[5 + 37 + 16]{};
    fin_rec[0] = 23; fin_rec[1] = 0x03; fin_rec[2] = 0x03;
    fin_rec[3] = 0; fin_rec[4] = 37 + 16;
    uint8_t c_nonce[12]{};
    make_record_nonce(c_hs_iv, 0, c_nonce);
    chacha20_poly1305_seal(c_hs_key, c_nonce, fin_rec, 5, fin_pt, 37, fin_rec + 5, fin_rec + 5 + 37);
    (void)net::tcp_send(fin_rec, sizeof(fin_rec));

    uint8_t derived2[32]{}, master_secret[32]{}, c_app[32]{}, s_app[32]{}, c_app_k[32]{}, c_app_iv[12]{}, s_app_k[32]{}, s_app_iv[12]{};
    hkdf_expand_label(hs_secret, "derived", empty_hash, 32, derived2, 32);
    hkdf_extract(derived2, 32, zeros32, 32, master_secret);
    hkdf_expand_label(master_secret, "c ap traffic", hs_tr_hash, 32, c_app, 32);
    hkdf_expand_label(master_secret, "s ap traffic", hs_tr_hash, 32, s_app, 32);
    hkdf_expand_label(c_app, "key", nullptr, 0, c_app_k, 32);
    hkdf_expand_label(c_app, "iv", nullptr, 0, c_app_iv, 12);
    hkdf_expand_label(s_app, "key", nullptr, 0, s_app_k, 32);
    hkdf_expand_label(s_app, "iv", nullptr, 0, s_app_iv, 12);

    // Build inner HTTP/1.1 request + ContentType=23 byte
    char http_req[512]{};
    size_t rp = 0;
    auto app_s = [&](const char* s) { for (size_t i = 0; s && s[i] && rp + 2 < sizeof(http_req); ++i) http_req[rp++] = s[i]; };
    app_s("GET "); app_s((path && path[0]) ? path : "/");
    app_s(" HTTP/1.1\r\nHost: "); app_s(hostname);
    app_s("\r\nUser-Agent: TristOS-TLS13/4.2\r\nConnection: close\r\n\r\n");
    http_req[rp++] = 23; // Application Data inner type

    uint8_t app_rec[5 + 512 + 16]{};
    const uint16_t ct_total = static_cast<uint16_t>(rp + 16);
    app_rec[0] = 23; app_rec[1] = 0x03; app_rec[2] = 0x03;
    app_rec[3] = static_cast<uint8_t>(ct_total >> 8);
    app_rec[4] = static_cast<uint8_t>(ct_total & 0xFFu);
    make_record_nonce(c_app_iv, 0, c_nonce);
    chacha20_poly1305_seal(c_app_k, c_nonce, app_rec, 5,
                           reinterpret_cast<const uint8_t*>(http_req), rp,
                           app_rec + 5, app_rec + 5 + rp);
    (void)net::tcp_send(app_rec, 5 + ct_total);

    size_t out_pos = 0;
    uint64_t s_app_seq = 0;
    for (int iter = 0; iter < 6 && out_pos + 1 < out_cap; ++iter) {
        const size_t n = net::tcp_recv(rx, sizeof(rx), 1500);
        if (n == 0) break;
        size_t o = 0;
        while (o + 5 <= n) {
            const uint8_t ctype = rx[o];
            const uint16_t rlen = rd16_be(rx + o + 3);
            if (o + 5 + rlen > n) break;
            if (ctype == 23 && rlen > 17 && rlen <= sizeof(dec)) {
                uint8_t sn[12]{};
                make_record_nonce(s_app_iv, s_app_seq++, sn);
                if (chacha20_poly1305_open(s_app_k, sn, rx + o, 5,
                                           rx + o + 5, rlen - 16, rx + o + 5 + rlen - 16, dec)) {
                    size_t pt_len = rlen - 16;
                    while (pt_len > 0 && dec[pt_len - 1] == 0) --pt_len;
                    if (pt_len > 0 && dec[pt_len - 1] == 23) {
                        const size_t copy_n = pt_len - 1;
                        for (size_t i = 0; i < copy_n && out_pos + 1 < out_cap; ++i) {
                            out_response[out_pos++] = static_cast<char>(dec[i]);
                        }
                    }
                }
            }
            o += 5 + rlen;
        }
    }
    out_response[out_pos] = '\0';
    if (out_len) *out_len = out_pos;
    if (out_summary) out_summary->connected = (out_pos > 0);
    net::tcp_close();

    crypto::secure_zero(hs_secret, sizeof(hs_secret));
    crypto::secure_zero(master_secret, sizeof(master_secret));
    crypto::secure_zero(c_app_k, sizeof(c_app_k));
    crypto::secure_zero(s_app_k, sizeof(s_app_k));
    return (out_pos > 0) ? Status::Ok : Status::Timeout;
}

const char* status_to_string(Status status) {
    switch (status) {
        case Status::Ok:                return "Ok";
        case Status::InvalidArg:        return "InvalidArg";
        case Status::ConnectFailed:     return "ConnectFailed";
        case Status::HandshakeFailed:   return "HandshakeFailed";
        case Status::UnsupportedCipher: return "UnsupportedCipher";
        case Status::UntrustedCert:     return "UntrustedCert";
        case Status::DecryptFailed:     return "DecryptFailed";
        case Status::Timeout:           return "Timeout";
        default:                        return "Unknown";
    }
}

} // namespace trist::tls
