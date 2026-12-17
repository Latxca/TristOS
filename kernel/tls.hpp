// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "net.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::tls {

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    ConnectFailed,
    HandshakeFailed,
    UnsupportedCipher,
    UntrustedCert,
    DecryptFailed,
    Timeout
};

struct HandshakeSummary {
    bool connected;
    uint16_t tls_version;   // e.g. 0x0304 (TLS 1.3) or 0x0303 (TLS 1.2)
    uint16_t cipher_suite;  // e.g. 0x1303 TLS_CHACHA20_POLY1305_SHA256
    bool cert_seen;
    bool cert_trusted;
    char cert_subject[64];
    char cert_issuer[64];
};

// Low-level X25519 (RFC 7748), HKDF-SHA256, and ChaCha20-Poly1305 AEAD (RFC 8439)
void x25519(uint8_t out_shared[32], const uint8_t scalar[32], const uint8_t u_coord[32]);
void hkdf_extract(const uint8_t* salt, size_t salt_len, const uint8_t* ikm, size_t ikm_len, uint8_t out_prk[32]);
void hkdf_expand_label(const uint8_t secret[32], const char* label, const uint8_t* ctx, size_t ctx_len, uint8_t* out, size_t out_len);
void poly1305_mac(const uint8_t key32[32], const uint8_t* msg, size_t len, uint8_t out_tag[16]);
void chacha20_poly1305_seal(const uint8_t key[32], const uint8_t nonce[12],
                            const uint8_t* aad, size_t aad_len,
                            const uint8_t* pt, size_t len,
                            uint8_t* ct, uint8_t tag[16]);
bool chacha20_poly1305_open(const uint8_t key[32], const uint8_t nonce[12],
                            const uint8_t* aad, size_t aad_len,
                            const uint8_t* ct, size_t len,
                            const uint8_t tag[16], uint8_t* pt);

// TLS 1.3 HTTPS GET client over net::tcp_*
Status https_get(net::Ipv4Address server_ip,
                 uint16_t port,
                 const char* hostname,
                 const char* path,
                 char* out_response,
                 size_t out_cap,
                 size_t* out_len,
                 HandshakeSummary* out_summary = nullptr);

const char* status_to_string(Status status);

} // namespace trist::tls
