// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint64_t trist_c_xorshift64(uint64_t* state);
uint32_t trist_c_crc32(uint32_t seed, const uint8_t* data, size_t len);
uint32_t trist_c_adler32(const uint8_t* data, size_t len);
size_t   trist_c_rle_compress(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap);
size_t   trist_c_rle_decompress(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap);
size_t   trist_c_hex_format_line(uint64_t base_off, const uint8_t* row, size_t row_len, char* out, size_t cap);

#ifdef __cplusplus
}
#endif

