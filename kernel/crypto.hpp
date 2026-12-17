// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::crypto {

struct ChaCha20 {
    uint32_t state[16];
    void init(const uint8_t key[32], uint32_t counter, const uint8_t nonce[12]);
    void crypt(uint8_t* data, uint64_t length);
    void wipe();
};

// Compiler-barrier volatile zeroization for purging keys from RAM.
void secure_zero(void* ptr, size_t len);

// Constant-time MAC / digest verification.
bool constant_time_eq(const uint8_t* a, const uint8_t* b, size_t len);

// Password-based 256-bit Key Encryption Key (KEK) derivation via iterated HMAC-SHA256.
void derive_kek(const char* password, const uint8_t salt[16], uint32_t iterations, uint8_t out_kek[32]);

} // namespace trist::crypto
