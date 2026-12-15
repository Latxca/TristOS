// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// Freestanding C11 utility runtime for TristOS 4.1.

#include "c_runtime.h"

uint64_t trist_c_xorshift64(uint64_t* state) {
    if (!state) return 0x9E3779B97F4A7C15ULL;
    uint64_t x = *state;
    if (x == 0) x = 0x85EBCA6B4F71C93DULL;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;
    return x * 0x2545F4914F6CDD1DULL;
}

uint32_t trist_c_crc32(uint32_t seed, const uint8_t* data, size_t len) {
    if (!data && len > 0) return seed;
    uint32_t crc = ~seed;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return ~crc;
}

uint32_t trist_c_adler32(const uint8_t* data, size_t len) {
    uint32_t a = 1u;
    uint32_t b = 0u;
    if (!data) return 1u;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

size_t trist_c_rle_compress(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap) {
    if (!src || !dst || dst_cap < 2) return 0;
    size_t i = 0;
    size_t out = 0;
    while (i < src_len && out + 2 <= dst_cap) {
        const uint8_t val = src[i];
        size_t run = 1;
        while (i + run < src_len && src[i + run] == val && run < 255u) {
            ++run;
        }
        dst[out++] = (uint8_t)run;
        dst[out++] = val;
        i += run;
    }
    return (i == src_len) ? out : 0;
}

size_t trist_c_rle_decompress(const uint8_t* src, size_t src_len, uint8_t* dst, size_t dst_cap) {
    if (!src || !dst) return 0;
    size_t i = 0;
    size_t out = 0;
    while (i + 1 < src_len) {
        const uint8_t run = src[i++];
        const uint8_t val = src[i++];
        for (uint8_t k = 0; k < run && out < dst_cap; ++k) {
            dst[out++] = val;
        }
    }
    return out;
}

size_t trist_c_hex_format_line(uint64_t base_off, const uint8_t* row, size_t row_len, char* out, size_t cap) {
    static const char kHex[] = "0123456789ABCDEF";
    if (!out || cap < 2 || (!row && row_len > 0)) return 0;
    if (row_len > 16) row_len = 16;

    size_t p = 0;
    for (int nib = 7; nib >= 0 && p + 1 < cap; --nib) {
        out[p++] = kHex[(base_off >> (nib * 4)) & 0xFu];
    }
    if (p + 2 < cap) { out[p++] = ':'; out[p++] = ' '; }

    for (size_t i = 0; i < 16 && p + 3 < cap; ++i) {
        if (i < row_len) {
            out[p++] = kHex[(row[i] >> 4) & 0xFu];
            out[p++] = kHex[row[i] & 0xFu];
        } else {
            out[p++] = ' ';
            out[p++] = ' ';
        }
        out[p++] = (i == 7) ? '-' : ' ';
    }
    if (p + 2 < cap) { out[p++] = ' '; out[p++] = '|'; }
    for (size_t i = 0; i < row_len && p + 1 < cap; ++i) {
        const uint8_t c = row[i];
        out[p++] = (c >= 32u && c < 127u) ? (char)c : '.';
    }
    if (p + 1 < cap) out[p++] = '|';
    out[p] = '\0';
    return p;
}

