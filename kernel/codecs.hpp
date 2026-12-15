// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

extern "C" {

struct TristNaluInfo {
    uint8_t valid;
    uint8_t codec_id;
    uint8_t nalu_type;
    uint8_t is_keyframe;
    uint32_t start_offset;
    uint32_t payload_size;
    uint32_t width;
    uint32_t height;
};

struct TristX509Info {
    uint8_t valid;
    uint8_t is_ca;
    uint8_t version;
    uint8_t reserved;
    char subject_cn[64];
    char issuer_cn[64];
    char not_before[24];
    char not_after[24];
    char serial_hex[40];
};

int32_t trist_codec_parse_nalu(uint8_t codec_id, const uint8_t* data, size_t len, TristNaluInfo* out_info);
int32_t trist_codec_i420_to_bgra(const uint8_t* y_ptr,
                                 const uint8_t* u_ptr,
                                 const uint8_t* v_ptr,
                                 uint32_t width,
                                 uint32_t height,
                                 uint32_t* out_bgra,
                                 size_t out_cap_pixels);
int32_t trist_x509_inspect_der(const uint8_t* der_ptr, size_t len, TristX509Info* out_info);
void trist_sha256(const uint8_t* data_ptr, size_t len, uint8_t out_hash[32]);
void trist_hmac_sha256(const uint8_t* key_ptr,
                       size_t key_len,
                       const uint8_t* msg_ptr,
                       size_t msg_len,
                       uint8_t out_mac[32]);
int32_t trist_base64_encode(const uint8_t* src_ptr, size_t src_len, char* dst_ptr, size_t dst_cap, size_t* out_len);
int32_t trist_base64_decode(const char* src_ptr, size_t src_len, uint8_t* dst_ptr, size_t dst_cap, size_t* out_len);
uint64_t trist_fnv1a_64(const uint8_t* data_ptr, size_t len);

} // extern "C"
