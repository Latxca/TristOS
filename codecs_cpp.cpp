// SPDX-License-Identifier: BSD-3-Clause AND Apache-2.0
// Freestanding C++17 fallback matching rust/trist_codecs/src/lib.rs ABI
// Derived in part from DevToolsandStuff/cros-codecs-main (ChromiumOS Authors, BSD-3-Clause)
// and DevToolsandStuff/certificates-master (Smallstep Labs, Apache-2.0).

#include "codecs.hpp"

namespace {

void zero_mem(void* dst, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) d[i] = 0;
}

class BitReader {
public:
    BitReader(const uint8_t* data, size_t len, bool needs_epb)
        : data_(data), len_(len), pos_(0), curr_(0), rem_(0), prev2_(0xFFFFu), epb_(needs_epb) {}

    bool read_bits(size_t n, uint32_t& out) {
        if (n > 31) return false;
        size_t left = n;
        uint32_t val = 0;
        while (rem_ < left) {
            val |= static_cast<uint32_t>(curr_) << (left - rem_);
            left -= rem_;
            if (!next_byte(curr_)) return false;
            rem_ = 8;
        }
        val |= static_cast<uint32_t>(curr_ >> (rem_ - left));
        if (n < 32) val &= (1u << n) - 1u;
        rem_ -= left;
        out = val;
        return true;
    }

    bool read_ue(uint32_t& out) {
        size_t zeros = 0;
        while (zeros < 31) {
            uint32_t bit = 0;
            if (!read_bits(1, bit)) return false;
            if (bit == 1) break;
            ++zeros;
        }
        if (zeros == 0) {
            out = 0;
            return true;
        }
        uint32_t suffix = 0;
        if (!read_bits(zeros, suffix)) return false;
        out = ((1u << zeros) - 1u) + suffix;
        return true;
    }

private:
    bool next_byte(uint8_t& out_b) {
        while (pos_ < len_) {
            const uint8_t b = data_[pos_++];
            if (epb_ && prev2_ == 0x0000u && b == 0x03u) {
                prev2_ = 0x0003u;
                continue;
            }
            prev2_ = static_cast<uint16_t>((prev2_ << 8) | b);
            out_b = b;
            return true;
        }
        return false;
    }

    const uint8_t* data_;
    size_t len_;
    size_t pos_;
    uint8_t curr_;
    size_t rem_;
    uint16_t prev2_;
    bool epb_;
};

bool find_annex_b_start(const uint8_t* data, size_t len, size_t& sc_off, size_t& nalu_off) {
    for (size_t i = 0; i + 3 <= len; ++i) {
        if (data[i] == 0x00 && data[i + 1] == 0x00) {
            if (data[i + 2] == 0x01) {
                sc_off = (i > 0 && data[i - 1] == 0x00) ? (i - 1) : i;
                nalu_off = i + 3;
                return true;
            }
            if (i + 4 <= len && data[i + 2] == 0x00 && data[i + 3] == 0x01) {
                sc_off = i;
                nalu_off = i + 4;
                return true;
            }
        }
    }
    return false;
}

uint8_t clamp_u8(int32_t v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return static_cast<uint8_t>(v);
}

struct DerSlice {
    const uint8_t* ptr;
    size_t len;
};

bool read_der_tlv(DerSlice in, uint8_t& tag, DerSlice& val, DerSlice& rest) {
    if (in.len < 2) return false;
    tag = in.ptr[0];
    const uint8_t lb = in.ptr[1];
    size_t len = 0;
    size_t hdr = 2;
    if ((lb & 0x80u) == 0) {
        len = lb;
    } else {
        const size_t cnt = lb & 0x7Fu;
        if (cnt == 0 || cnt > 4 || in.len < 2 + cnt) return false;
        for (size_t i = 0; i < cnt; ++i) len = (len << 8) | in.ptr[2 + i];
        hdr = 2 + cnt;
    }
    if (in.len < hdr + len) return false;
    val = {in.ptr + hdr, len};
    rest = {in.ptr + hdr + len, in.len - hdr - len};
    return true;
}

void copy_ascii(char* dst, size_t cap, DerSlice src) {
    if (!dst || cap == 0) return;
    size_t n = (src.len < cap - 1) ? src.len : (cap - 1);
    for (size_t i = 0; i < n; ++i) dst[i] = static_cast<char>(src.ptr[i]);
    dst[n] = '\0';
}

void extract_cn(DerSlice name_der, char* out, size_t cap) {
    DerSlice cur = name_der;
    uint8_t tag = 0;
    DerSlice rdn{}, rest{};
    while (read_der_tlv(cur, tag, rdn, rest)) {
        cur = rest;
        if (tag != 0x31) continue;
        DerSlice atv = rdn;
        uint8_t st = 0;
        DerSlice seq{}, atv_rest{};
        while (read_der_tlv(atv, st, seq, atv_rest)) {
            atv = atv_rest;
            if (st != 0x30) continue;
            uint8_t ot = 0;
            DerSlice oid{}, after_oid{};
            if (read_der_tlv(seq, ot, oid, after_oid) && ot == 0x06 &&
                oid.len == 3 && oid.ptr[0] == 0x55 && oid.ptr[1] == 0x04 && oid.ptr[2] == 0x03) {
                uint8_t vt = 0;
                DerSlice v{}, dummy{};
                if (read_der_tlv(after_oid, vt, v, dummy)) {
                    copy_ascii(out, cap, v);
                    return;
                }
            }
        }
    }
}

inline uint32_t rotr32(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

constexpr uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

void sha256_block(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64]{};
    for (size_t i = 0; i < 16; ++i) {
        w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
               (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
               (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
               static_cast<uint32_t>(block[i * 4 + 3]);
    }
    for (size_t i = 16; i < 64; ++i) {
        const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (size_t i = 0; i < 64; ++i) {
        const uint32_t s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        const uint32_t ch = (e & f) ^ ((~e) & g);
        const uint32_t t1 = h + s1 + ch + kSha256K[i] + w[i];
        const uint32_t s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        const uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

} // namespace

extern "C" {

int32_t trist_codec_parse_nalu(uint8_t codec_id, const uint8_t* data, size_t len, TristNaluInfo* out_info) {
    if (!data || !out_info || len == 0) return -1;
    zero_mem(out_info, sizeof(*out_info));
    out_info->codec_id = codec_id;

    if (codec_id == 0) {
        size_t sc_off = 0, nalu_off = 0;
        if (!find_annex_b_start(data, len, sc_off, nalu_off) || nalu_off >= len) return -2;
        const uint8_t nal_type = data[nalu_off] & 0x1Fu;
        out_info->valid = 1;
        out_info->nalu_type = nal_type;
        out_info->is_keyframe = (nal_type == 5 || nal_type == 7) ? 1 : 0;
        out_info->start_offset = static_cast<uint32_t>(sc_off);
        out_info->payload_size = static_cast<uint32_t>(len - nalu_off);
        if (nal_type == 7 && nalu_off + 4 < len) {
            BitReader br(data + nalu_off + 4, len - (nalu_off + 4), true);
            uint32_t dummy = 0, pic_w = 0, pic_h = 0, poc = 0;
            (void)br.read_ue(dummy);
            const uint8_t prof = data[nalu_off + 1];
            if (prof == 100 || prof == 110 || prof == 122 || prof == 244) {
                uint32_t chroma = 0;
                if (br.read_ue(chroma)) {
                    if (chroma == 3) (void)br.read_bits(1, dummy);
                    (void)br.read_ue(dummy);
                    (void)br.read_ue(dummy);
                    (void)br.read_bits(1, dummy);
                    (void)br.read_bits(1, dummy);
                }
            }
            (void)br.read_ue(dummy);
            if (br.read_ue(poc)) {
                if (poc == 0) (void)br.read_ue(dummy);
                else if (poc == 1) {
                    (void)br.read_bits(1, dummy);
                    (void)br.read_ue(dummy);
                    (void)br.read_ue(dummy);
                    uint32_t nref = 0;
                    if (br.read_ue(nref)) {
                        for (uint32_t r = 0; r < nref && r < 16; ++r) (void)br.read_ue(dummy);
                    }
                }
            }
            (void)br.read_ue(dummy);
            (void)br.read_bits(1, dummy);
            if (br.read_ue(pic_w) && br.read_ue(pic_h)) {
                out_info->width = (pic_w + 1) * 16;
                out_info->height = (pic_h + 1) * 16;
            }
        }
        return 0;
    } else if (codec_id == 1) {
        size_t sc_off = 0, nalu_off = 0;
        if (!find_annex_b_start(data, len, sc_off, nalu_off) || nalu_off + 1 >= len) return -2;
        const uint8_t nal_type = (data[nalu_off] >> 1) & 0x3Fu;
        out_info->valid = 1;
        out_info->nalu_type = nal_type;
        out_info->is_keyframe = ((nal_type >= 19 && nal_type <= 21) || nal_type == 33) ? 1 : 0;
        out_info->start_offset = static_cast<uint32_t>(sc_off);
        out_info->payload_size = static_cast<uint32_t>(len - nalu_off);
        return 0;
    } else if (codec_id == 2) {
        if (len < 10) return -1;
        const uint8_t ft = data[0] & 1u;
        out_info->valid = 1;
        out_info->nalu_type = ft;
        out_info->is_keyframe = (ft == 0) ? 1 : 0;
        out_info->payload_size = static_cast<uint32_t>(len);
        if (ft == 0 && data[3] == 0x9Du && data[4] == 0x01u && data[5] == 0x2Au) {
            out_info->width = (static_cast<uint32_t>(data[6]) | (static_cast<uint32_t>(data[7]) << 8)) & 0x3FFFu;
            out_info->height = (static_cast<uint32_t>(data[8]) | (static_cast<uint32_t>(data[9]) << 8)) & 0x3FFFu;
        }
        return 0;
    } else if (codec_id == 3) {
        if (len < 3 || ((data[0] >> 6) & 0x3u) != 2u) return -1;
        const uint8_t show_existing = (data[0] >> 3) & 1u;
        const uint8_t ft = (data[0] >> 2) & 1u;
        out_info->valid = 1;
        out_info->nalu_type = ft;
        out_info->is_keyframe = (show_existing == 0 && ft == 0) ? 1 : 0;
        out_info->payload_size = static_cast<uint32_t>(len);
        return 0;
    } else if (codec_id == 4) {
        const uint8_t obu = (data[0] >> 3) & 0x0Fu;
        out_info->valid = 1;
        out_info->nalu_type = obu;
        out_info->is_keyframe = (obu == 1 || obu == 6) ? 1 : 0;
        out_info->payload_size = static_cast<uint32_t>(len);
        return 0;
    }
    return -1;
}

int32_t trist_codec_i420_to_bgra(const uint8_t* y_ptr,
                                 const uint8_t* u_ptr,
                                 const uint8_t* v_ptr,
                                 uint32_t width,
                                 uint32_t height,
                                 uint32_t* out_bgra,
                                 size_t out_cap_pixels) {
    if (!y_ptr || !u_ptr || !v_ptr || !out_bgra || width == 0 || height == 0) return -1;
    const size_t w = width, h = height;
    if (w * h > out_cap_pixels) return -1;
    const size_t cw = (w + 1) / 2;
    for (size_t row = 0; row < h; ++row) {
        for (size_t col = 0; col < w; ++col) {
            const int32_t y = static_cast<int32_t>(y_ptr[row * w + col]) - 16;
            const int32_t u = static_cast<int32_t>(u_ptr[(row / 2) * cw + (col / 2)]) - 128;
            const int32_t v = static_cast<int32_t>(v_ptr[(row / 2) * cw + (col / 2)]) - 128;
            const int32_t c = 298 * y;
            const uint8_t r = clamp_u8((c + 409 * v + 128) >> 8);
            const uint8_t g = clamp_u8((c - 100 * u - 208 * v + 128) >> 8);
            const uint8_t b = clamp_u8((c + 516 * u + 128) >> 8);
            out_bgra[row * w + col] = (0xFFu << 24) | (static_cast<uint32_t>(r) << 16) |
                                      (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
    }
    return 0;
}

int32_t trist_x509_inspect_der(const uint8_t* der_ptr, size_t len, TristX509Info* out_info) {
    if (!der_ptr || !out_info || len < 16) return -1;
    zero_mem(out_info, sizeof(*out_info));
    out_info->version = 1;

    uint8_t tag = 0;
    DerSlice cert_body{}, tbs{}, dummy{};
    if (!read_der_tlv({der_ptr, len}, tag, cert_body, dummy) || tag != 0x30) return -2;
    if (!read_der_tlv(cert_body, tag, tbs, dummy) || tag != 0x30) return -2;

    DerSlice cur = tbs;
    DerSlice val{}, rest{};
    if (read_der_tlv(cur, tag, val, rest) && tag == 0xA0) {
        DerSlice vb{}, dr{};
        uint8_t vt = 0;
        if (read_der_tlv(val, vt, vb, dr) && vt == 0x02 && vb.len > 0) {
            out_info->version = static_cast<uint8_t>(vb.ptr[0] + 1);
        }
        cur = rest;
    }

    if (!read_der_tlv(cur, tag, val, rest) || tag != 0x02) return -2;
    const char* hex = "0123456789ABCDEF";
    size_t sp = 0;
    for (size_t i = 0; i < val.len && i < 18 && sp + 2 < sizeof(out_info->serial_hex); ++i) {
        out_info->serial_hex[sp++] = hex[(val.ptr[i] >> 4) & 0xF];
        out_info->serial_hex[sp++] = hex[val.ptr[i] & 0xF];
    }
    cur = rest;

    if (!read_der_tlv(cur, tag, val, rest) || tag != 0x30) return -2;
    cur = rest;

    DerSlice issuer_der{};
    if (!read_der_tlv(cur, tag, issuer_der, rest) || tag != 0x30) return -2;
    extract_cn(issuer_der, out_info->issuer_cn, sizeof(out_info->issuer_cn));
    cur = rest;

    DerSlice validity_der{};
    if (!read_der_tlv(cur, tag, validity_der, rest) || tag != 0x30) return -2;
    {
        DerSlice nb{}, na{}, vr{};
        uint8_t t1 = 0, t2 = 0;
        if (read_der_tlv(validity_der, t1, nb, vr)) {
            copy_ascii(out_info->not_before, sizeof(out_info->not_before), nb);
            if (read_der_tlv(vr, t2, na, vr)) {
                copy_ascii(out_info->not_after, sizeof(out_info->not_after), na);
            }
        }
    }
    cur = rest;

    DerSlice subject_der{};
    if (!read_der_tlv(cur, tag, subject_der, rest) || tag != 0x30) return -2;
    extract_cn(subject_der, out_info->subject_cn, sizeof(out_info->subject_cn));
    cur = rest;

    if (!read_der_tlv(cur, tag, val, rest) || tag != 0x30) return -2;
    cur = rest;
    while (read_der_tlv(cur, tag, val, rest)) {
        cur = rest;
        if (tag == 0xA3) {
            DerSlice exts{}, d{};
            uint8_t st = 0;
            if (read_der_tlv(val, st, exts, d) && st == 0x30) {
                DerSlice ext_body{}, ex_next{};
                uint8_t et = 0;
                while (read_der_tlv(exts, et, ext_body, ex_next)) {
                    exts = ex_next;
                    if (et != 0x30) continue;
                    DerSlice oid{}, after_oid{};
                    uint8_t ot = 0;
                    if (read_der_tlv(ext_body, ot, oid, after_oid) && ot == 0x06 &&
                        oid.len == 3 && oid.ptr[0] == 0x55 && oid.ptr[1] == 0x1D && oid.ptr[2] == 0x13) {
                        DerSlice oct{}, r2{};
                        uint8_t t = 0;
                        if (read_der_tlv(after_oid, t, oct, r2)) {
                            if (t == 0x01) (void)read_der_tlv(r2, t, oct, r2);
                            if (t == 0x04) {
                                DerSlice bc{}, d2{};
                                uint8_t bt = 0;
                                if (read_der_tlv(oct, bt, bc, d2) && bt == 0x30) {
                                    DerSlice bv{}, d3{};
                                    uint8_t bvt = 0;
                                    if (read_der_tlv(bc, bvt, bv, d3) && bvt == 0x01 && bv.len > 0 && bv.ptr[0] != 0) {
                                        out_info->is_ca = 1;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    out_info->valid = 1;
    return 0;
}

void trist_sha256(const uint8_t* data_ptr, size_t len, uint8_t out_hash[32]) {
    if (!out_hash) return;
    uint32_t state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    uint8_t block[64]{};
    size_t pos = 0;
    for (size_t i = 0; i < len && data_ptr != nullptr; ++i) {
        block[pos++] = data_ptr[i];
        if (pos == 64) {
            sha256_block(state, block);
            pos = 0;
        }
    }
    block[pos++] = 0x80u;
    if (pos > 56) {
        while (pos < 64) block[pos++] = 0;
        sha256_block(state, block);
        pos = 0;
    }
    while (pos < 56) block[pos++] = 0;
    const uint64_t bit_len = static_cast<uint64_t>(len) * 8ULL;
    for (size_t i = 0; i < 8; ++i) {
        block[56 + i] = static_cast<uint8_t>((bit_len >> ((7 - i) * 8)) & 0xFFu);
    }
    sha256_block(state, block);
    for (size_t i = 0; i < 8; ++i) {
        out_hash[i * 4 + 0] = static_cast<uint8_t>((state[i] >> 24) & 0xFFu);
        out_hash[i * 4 + 1] = static_cast<uint8_t>((state[i] >> 16) & 0xFFu);
        out_hash[i * 4 + 2] = static_cast<uint8_t>((state[i] >> 8) & 0xFFu);
        out_hash[i * 4 + 3] = static_cast<uint8_t>(state[i] & 0xFFu);
    }
}

void trist_hmac_sha256(const uint8_t* key_ptr,
                       size_t key_len,
                       const uint8_t* msg_ptr,
                       size_t msg_len,
                       uint8_t out_mac[32]) {
    if (!out_mac) return;
    uint8_t k_block[64]{};
    if (key_ptr && key_len > 64) {
        trist_sha256(key_ptr, key_len, k_block);
    } else if (key_ptr) {
        for (size_t i = 0; i < key_len; ++i) k_block[i] = key_ptr[i];
    }

    uint8_t ipad[64]{};
    uint8_t opad[64]{};
    for (size_t i = 0; i < 64; ++i) {
        ipad[i] = static_cast<uint8_t>(k_block[i] ^ 0x36u);
        opad[i] = static_cast<uint8_t>(k_block[i] ^ 0x5Cu);
    }

    uint32_t inner_state[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    sha256_block(inner_state, ipad);

    uint8_t blk[64]{};
    size_t pos = 0;
    for (size_t i = 0; i < msg_len && msg_ptr != nullptr; ++i) {
        blk[pos++] = msg_ptr[i];
        if (pos == 64) {
            sha256_block(inner_state, blk);
            pos = 0;
        }
    }
    blk[pos++] = 0x80u;
    if (pos > 56) {
        while (pos < 64) blk[pos++] = 0;
        sha256_block(inner_state, blk);
        pos = 0;
    }
    while (pos < 56) blk[pos++] = 0;
    const uint64_t inner_bits = static_cast<uint64_t>(64 + msg_len) * 8ULL;
    for (size_t i = 0; i < 8; ++i) {
        blk[56 + i] = static_cast<uint8_t>((inner_bits >> ((7 - i) * 8)) & 0xFFu);
    }
    sha256_block(inner_state, blk);

    uint8_t outer_buf[96]{};
    for (size_t i = 0; i < 64; ++i) outer_buf[i] = opad[i];
    for (size_t i = 0; i < 8; ++i) {
        outer_buf[64 + i * 4 + 0] = static_cast<uint8_t>((inner_state[i] >> 24) & 0xFFu);
        outer_buf[64 + i * 4 + 1] = static_cast<uint8_t>((inner_state[i] >> 16) & 0xFFu);
        outer_buf[64 + i * 4 + 2] = static_cast<uint8_t>((inner_state[i] >> 8) & 0xFFu);
        outer_buf[64 + i * 4 + 3] = static_cast<uint8_t>(inner_state[i] & 0xFFu);
    }
    trist_sha256(outer_buf, sizeof(outer_buf), out_mac);
}

int32_t trist_base64_encode(const uint8_t* src_ptr, size_t src_len, char* dst_ptr, size_t dst_cap, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!dst_ptr || dst_cap == 0) return -1;
    static constexpr char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t si = 0;
    size_t di = 0;
    while (si < src_len && src_ptr != nullptr) {
        if (di + 5 > dst_cap) return -1;
        const uint32_t b0 = src_ptr[si];
        const uint32_t b1 = (si + 1 < src_len) ? src_ptr[si + 1] : 0u;
        const uint32_t b2 = (si + 2 < src_len) ? src_ptr[si + 2] : 0u;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        dst_ptr[di + 0] = kTbl[(triple >> 18) & 0x3Fu];
        dst_ptr[di + 1] = kTbl[(triple >> 12) & 0x3Fu];
        dst_ptr[di + 2] = (si + 1 < src_len) ? kTbl[(triple >> 6) & 0x3Fu] : '=';
        dst_ptr[di + 3] = (si + 2 < src_len) ? kTbl[triple & 0x3Fu] : '=';
        di += 4;
        si += 3;
    }
    if (di < dst_cap) dst_ptr[di] = '\0';
    if (out_len) *out_len = di;
    return 0;
}

int32_t trist_base64_decode(const char* src_ptr, size_t src_len, uint8_t* dst_ptr, size_t dst_cap, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!src_ptr || !dst_ptr) return -1;
    uint32_t val = 0;
    uint32_t bits = 0;
    size_t di = 0;
    for (size_t i = 0; i < src_len; ++i) {
        const char c = src_ptr[i];
        if (c == '=' || c == '\r' || c == '\n' || c == ' ') continue;
        uint32_t d = 0;
        if (c >= 'A' && c <= 'Z') d = static_cast<uint32_t>(c - 'A');
        else if (c >= 'a' && c <= 'z') d = static_cast<uint32_t>(c - 'a' + 26);
        else if (c >= '0' && c <= '9') d = static_cast<uint32_t>(c - '0' + 52);
        else if (c == '+') d = 62;
        else if (c == '/') d = 63;
        else return -1;
        val = (val << 6) | d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (di >= dst_cap) return -1;
            dst_ptr[di++] = static_cast<uint8_t>((val >> bits) & 0xFFu);
        }
    }
    if (out_len) *out_len = di;
    return 0;
}

uint64_t trist_fnv1a_64(const uint8_t* data_ptr, size_t len) {
    uint64_t h = 0xcbf29ce484222325ULL;
    if (!data_ptr) return h;
    for (size_t i = 0; i < len; ++i) {
        h ^= data_ptr[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

} // extern "C"
