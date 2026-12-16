// SPDX-License-Identifier: BSD-3-Clause AND Apache-2.0
// Derived in part from DevToolsandStuff/cros-codecs-main (ChromiumOS Authors, BSD-3-Clause)
// and DevToolsandStuff/certificates-master (Smallstep Labs, Apache-2.0).

#![no_std]

use core::panic::PanicInfo;

#[panic_handler]
fn panic(_info: &PanicInfo) -> ! {
    loop {
        core::hint::spin_loop();
    }
}

#[repr(C)]
pub struct TristNaluInfo {
    pub valid: u8,
    pub codec_id: u8,
    pub nalu_type: u8,
    pub is_keyframe: u8,
    pub start_offset: u32,
    pub payload_size: u32,
    pub width: u32,
    pub height: u32,
}

#[repr(C)]
pub struct TristX509Info {
    pub valid: u8,
    pub is_ca: u8,
    pub version: u8,
    pub reserved: u8,
    pub subject_cn: [u8; 64],
    pub issuer_cn: [u8; 64],
    pub not_before: [u8; 24],
    pub not_after: [u8; 24],
    pub serial_hex: [u8; 40],
}

/// BitReader with optional H.264/H.265 emulation-prevention byte (0x000003) skipping,
/// adapted for no_std from DevToolsandStuff/cros-codecs-main/src/bitstream_utils.rs.
struct BitReader<'a> {
    data: &'a [u8],
    pos: usize,
    curr_byte: u8,
    rem_bits: usize,
    prev_two_bytes: u16,
    needs_epb: bool,
}

impl<'a> BitReader<'a> {
    fn new(data: &'a [u8], needs_epb: bool) -> Self {
        Self {
            data,
            pos: 0,
            curr_byte: 0,
            rem_bits: 0,
            prev_two_bytes: 0xFFFF,
            needs_epb,
        }
    }

    fn next_byte(&mut self) -> Option<u8> {
        loop {
            if self.pos >= self.data.len() {
                return None;
            }
            let b = self.data[self.pos];
            self.pos += 1;
            if self.needs_epb && self.prev_two_bytes == 0x0000 && b == 0x03 {
                self.prev_two_bytes = 0x0003;
                continue;
            }
            self.prev_two_bytes = (self.prev_two_bytes << 8) | (b as u16);
            return Some(b);
        }
    }

    fn read_bits(&mut self, n: usize) -> Option<u32> {
        if n > 31 {
            return None;
        }
        let mut left = n;
        let mut out = 0u32;
        while self.rem_bits < left {
            out |= (self.curr_byte as u32) << (left - self.rem_bits);
            left -= self.rem_bits;
            self.curr_byte = self.next_byte()?;
            self.rem_bits = 8;
        }
        out |= (self.curr_byte >> (self.rem_bits - left)) as u32;
        if n < 32 {
            out &= (1u32 << n) - 1;
        }
        self.rem_bits -= left;
        Some(out)
    }

    fn read_ue(&mut self) -> Option<u32> {
        let mut zeros = 0usize;
        while zeros < 31 {
            if self.read_bits(1)? == 1 {
                break;
            }
            zeros += 1;
        }
        if zeros == 0 {
            return Some(0);
        }
        let suffix = self.read_bits(zeros)?;
        Some(((1u32 << zeros) - 1) + suffix)
    }
}

fn find_annex_b_start(data: &[u8]) -> Option<(usize, usize)> {
    let mut i = 0usize;
    while i + 3 <= data.len() {
        if data[i] == 0x00 && data[i + 1] == 0x00 {
            if data[i + 2] == 0x01 {
                let start = if i > 0 && data[i - 1] == 0x00 { i - 1 } else { i };
                return Some((start, i + 3));
            }
            if i + 4 <= data.len() && data[i + 2] == 0x00 && data[i + 3] == 0x01 {
                return Some((i, i + 4));
            }
        }
        i += 1;
    }
    None
}

#[no_mangle]
pub unsafe extern "C" fn trist_codec_parse_nalu(
    codec_id: u8,
    data_ptr: *const u8,
    len: usize,
    out_info: *mut TristNaluInfo,
) -> i32 {
    if data_ptr.is_null() || out_info.is_null() || len == 0 {
        return -1;
    }
    let data = core::slice::from_raw_parts(data_ptr, len);
    let out = &mut *out_info;
    *out = TristNaluInfo {
        valid: 0,
        codec_id,
        nalu_type: 0,
        is_keyframe: 0,
        start_offset: 0,
        payload_size: 0,
        width: 0,
        height: 0,
    };

    match codec_id {
        // 0 = H.264 (Annex B)
        0 => {
            if let Some((sc_off, nalu_off)) = find_annex_b_start(data) {
                if nalu_off >= data.len() {
                    return -1;
                }
                let nal_hdr = data[nalu_off];
                let nal_type = nal_hdr & 0x1F;
                out.valid = 1;
                out.nalu_type = nal_type;
                out.is_keyframe = if nal_type == 5 || nal_type == 7 { 1 } else { 0 };
                out.start_offset = sc_off as u32;
                out.payload_size = (data.len() - nalu_off) as u32;

                // Parse basic SPS (nal_type == 7) dimensions via Exp-Golomb
                if nal_type == 7 && nalu_off + 4 < data.len() {
                    let profile_idc = data[nalu_off + 1];
                    let mut br = BitReader::new(&data[nalu_off + 4..], true);
                    let _sps_id = br.read_ue();
                    if profile_idc == 100 || profile_idc == 110 || profile_idc == 122 || profile_idc == 244 {
                        if let Some(chroma) = br.read_ue() {
                            if chroma == 3 {
                                let _ = br.read_bits(1);
                            }
                            let _ = br.read_ue();
                            let _ = br.read_ue();
                            let _ = br.read_bits(1);
                            if br.read_bits(1) == Some(1) {
                                // Skip scaling list flag if present; fallback cleanly
                            }
                        }
                    }
                    let _ = br.read_ue(); // log2_max_frame_num_minus4
                    if let Some(poc) = br.read_ue() {
                        if poc == 0 {
                            let _ = br.read_ue();
                        } else if poc == 1 {
                            let _ = br.read_bits(1);
                            let _ = br.read_ue();
                            let _ = br.read_ue();
                            if let Some(nref) = br.read_ue() {
                                for _ in 0..core::cmp::min(nref, 16) {
                                    let _ = br.read_ue();
                                }
                            }
                        }
                    }
                    let _ = br.read_ue(); // max_num_ref_frames
                    let _ = br.read_bits(1); // gaps_in_frame_num
                    if let (Some(pic_w_mbs), Some(pic_h_mbs)) = (br.read_ue(), br.read_ue()) {
                        out.width = (pic_w_mbs + 1) * 16;
                        out.height = (pic_h_mbs + 1) * 16;
                    }
                }
                return 0;
            }
            -2
        }
        // 1 = H.265 (Annex B)
        1 => {
            if let Some((sc_off, nalu_off)) = find_annex_b_start(data) {
                if nalu_off + 1 >= data.len() {
                    return -1;
                }
                let nal_type = (data[nalu_off] >> 1) & 0x3F;
                out.valid = 1;
                out.nalu_type = nal_type;
                out.is_keyframe = if (19..=21).contains(&nal_type) || nal_type == 33 { 1 } else { 0 };
                out.start_offset = sc_off as u32;
                out.payload_size = (data.len() - nalu_off) as u32;
                return 0;
            }
            -2
        }
        // 2 = VP8 uncompressed keyframe header
        2 => {
            if data.len() < 10 {
                return -1;
            }
            let frame_type = data[0] & 1; // 0 = keyframe
            out.valid = 1;
            out.nalu_type = frame_type;
            out.is_keyframe = if frame_type == 0 { 1 } else { 0 };
            out.payload_size = data.len() as u32;
            if frame_type == 0 && data[3] == 0x9D && data[4] == 0x01 && data[5] == 0x2A {
                let w = u16::from_le_bytes([data[6], data[7]]) & 0x3FFF;
                let h = u16::from_le_bytes([data[8], data[9]]) & 0x3FFF;
                out.width = w as u32;
                out.height = h as u32;
            }
            0
        }
        // 3 = VP9 frame marker
        3 => {
            if data.len() < 3 || ((data[0] >> 6) & 0x03) != 0b10 {
                return -1;
            }
            let show_existing = (data[0] >> 3) & 1;
            let frame_type = (data[0] >> 2) & 1;
            out.valid = 1;
            out.nalu_type = frame_type;
            out.is_keyframe = if show_existing == 0 && frame_type == 0 { 1 } else { 0 };
            out.payload_size = data.len() as u32;
            0
        }
        // 4 = AV1 OBU header
        4 => {
            let hdr = data[0];
            let obu_type = (hdr >> 3) & 0x0F;
            out.valid = 1;
            out.nalu_type = obu_type;
            out.is_keyframe = if obu_type == 1 || obu_type == 6 { 1 } else { 0 };
            out.payload_size = data.len() as u32;
            0
        }
        _ => -1,
    }
}

#[inline]
fn clamp_u8(v: i32) -> u8 {
    if v < 0 { 0 } else if v > 255 { 255 } else { v as u8 }
}

#[no_mangle]
pub unsafe extern "C" fn trist_codec_i420_to_bgra(
    y_ptr: *const u8,
    u_ptr: *const u8,
    v_ptr: *const u8,
    width: u32,
    height: u32,
    out_bgra: *mut u32,
    out_cap_pixels: usize,
) -> i32 {
    if y_ptr.is_null() || u_ptr.is_null() || v_ptr.is_null() || out_bgra.is_null() {
        return -1;
    }
    let w = width as usize;
    let h = height as usize;
    if w == 0 || h == 0 || w * h > out_cap_pixels {
        return -1;
    }
    let y_plane = core::slice::from_raw_parts(y_ptr, w * h);
    let cw = (w + 1) / 2;
    let ch = (h + 1) / 2;
    let u_plane = core::slice::from_raw_parts(u_ptr, cw * ch);
    let v_plane = core::slice::from_raw_parts(v_ptr, cw * ch);
    let out = core::slice::from_raw_parts_mut(out_bgra, w * h);

    for row in 0..h {
        for col in 0..w {
            let y = y_plane[row * w + col] as i32 - 16;
            let u = u_plane[(row / 2) * cw + (col / 2)] as i32 - 128;
            let v = v_plane[(row / 2) * cw + (col / 2)] as i32 - 128;
            let c = 298 * y;
            let r = clamp_u8((c + 409 * v + 128) >> 8);
            let g = clamp_u8((c - 100 * u - 208 * v + 128) >> 8);
            let b = clamp_u8((c + 516 * u + 128) >> 8);
            out[row * w + col] = (0xFFu32 << 24) | ((r as u32) << 16) | ((g as u32) << 8) | (b as u32);
        }
    }
    0
}

fn read_der_tlv<'a>(buf: &'a [u8]) -> Option<(u8, &'a [u8], &'a [u8])> {
    if buf.len() < 2 {
        return None;
    }
    let tag = buf[0];
    let len_byte = buf[1];
    let (len, hdr_len) = if (len_byte & 0x80) == 0 {
        (len_byte as usize, 2usize)
    } else {
        let count = (len_byte & 0x7F) as usize;
        if count == 0 || count > 4 || buf.len() < 2 + count {
            return None;
        }
        let mut l = 0usize;
        for i in 0..count {
            l = (l << 8) | (buf[2 + i] as usize);
        }
        (l, 2 + count)
    };
    if buf.len() < hdr_len + len {
        return None;
    }
    Some((tag, &buf[hdr_len..hdr_len + len], &buf[hdr_len + len..]))
}

fn copy_ascii_field(dst: &mut [u8], src: &[u8]) {
    let n = core::cmp::min(dst.len().saturating_sub(1), src.len());
    dst[..n].copy_from_slice(&src[..n]);
    dst[n] = 0;
}

fn extract_cn(name_der: &[u8], out: &mut [u8]) {
    let mut rdn_iter = name_der;
    while let Some((tag, rdn_val, rest)) = read_der_tlv(rdn_iter) {
        rdn_iter = rest;
        if tag != 0x31 {
            continue;
        }
        let mut atv_iter = rdn_val;
        while let Some((seq_tag, seq_val, atv_rest)) = read_der_tlv(atv_iter) {
            atv_iter = atv_rest;
            if seq_tag != 0x30 {
                continue;
            }
            if let Some((oid_tag, oid_val, after_oid)) = read_der_tlv(seq_val) {
                // OID 2.5.4.3 (commonName) = 55 04 03
                if oid_tag == 0x06 && oid_val == [0x55, 0x04, 0x03] {
                    if let Some((_, val_bytes, _)) = read_der_tlv(after_oid) {
                        copy_ascii_field(out, val_bytes);
                        return;
                    }
                }
            }
        }
    }
}

#[no_mangle]
pub unsafe extern "C" fn trist_x509_inspect_der(
    der_ptr: *const u8,
    len: usize,
    out_info: *mut TristX509Info,
) -> i32 {
    if der_ptr.is_null() || out_info.is_null() || len < 16 {
        return -1;
    }
    let der = core::slice::from_raw_parts(der_ptr, len);
    let out = &mut *out_info;
    *out = TristX509Info {
        valid: 0,
        is_ca: 0,
        version: 1,
        reserved: 0,
        subject_cn: [0; 64],
        issuer_cn: [0; 64],
        not_before: [0; 24],
        not_after: [0; 24],
        serial_hex: [0; 40],
    };

    let Some((0x30, cert_body, _)) = read_der_tlv(der) else { return -2; };
    let Some((0x30, tbs, _)) = read_der_tlv(cert_body) else { return -2; };

    let mut cur = tbs;
    // Optional explicit [0] version
    if let Some((tag, ver_inner, rest)) = read_der_tlv(cur) {
        if tag == 0xA0 {
            if let Some((0x02, vbytes, _)) = read_der_tlv(ver_inner) {
                if !vbytes.is_empty() {
                    out.version = vbytes[0].saturating_add(1);
                }
            }
            cur = rest;
        }
    }

    // Serial number
    let Some((0x02, serial, rest)) = read_der_tlv(cur) else { return -2; };
    let hex = b"0123456789ABCDEF";
    let mut sp = 0usize;
    for &b in serial.iter().take(18) {
        if sp + 2 < out.serial_hex.len() {
            out.serial_hex[sp] = hex[(b >> 4) as usize];
            out.serial_hex[sp + 1] = hex[(b & 0x0F) as usize];
            sp += 2;
        }
    }
    cur = rest;

    // Signature algorithm
    let Some((0x30, _, rest)) = read_der_tlv(cur) else { return -2; };
    cur = rest;

    // Issuer
    let Some((0x30, issuer_der, rest)) = read_der_tlv(cur) else { return -2; };
    extract_cn(issuer_der, &mut out.issuer_cn);
    cur = rest;

    // Validity
    let Some((0x30, validity_der, rest)) = read_der_tlv(cur) else { return -2; };
    if let Some((_, nb, vrest)) = read_der_tlv(validity_der) {
        copy_ascii_field(&mut out.not_before, nb);
        if let Some((_, na, _)) = read_der_tlv(vrest) {
            copy_ascii_field(&mut out.not_after, na);
        }
    }
    cur = rest;

    // Subject
    let Some((0x30, subject_der, rest)) = read_der_tlv(cur) else { return -2; };
    extract_cn(subject_der, &mut out.subject_cn);
    cur = rest;

    // SubjectPublicKeyInfo
    let Some((0x30, _, mut ext_cur)) = read_der_tlv(cur) else { return -2; };
    while let Some((tag, val, next)) = read_der_tlv(ext_cur) {
        ext_cur = next;
        if tag == 0xA3 {
            if let Some((0x30, mut exts, _)) = read_der_tlv(val) {
                while let Some((0x30, ext_body, ex_next)) = read_der_tlv(exts) {
                    exts = ex_next;
                    if let Some((0x06, oid, mut after_oid)) = read_der_tlv(ext_body) {
                        // BasicConstraints OID 2.5.29.19 = 55 1D 13
                        if oid == [0x55, 0x1D, 0x13] {
                            if let Some((t, octets, r2)) = read_der_tlv(after_oid) {
                                let oct = if t == 0x01 {
                                    if let Some((0x04, o, _)) = read_der_tlv(r2) { o } else { &[] }
                                } else if t == 0x04 {
                                    octets
                                } else {
                                    &[]
                                };
                                if let Some((0x30, bc_seq, _)) = read_der_tlv(oct) {
                                    if let Some((0x01, bool_val, _)) = read_der_tlv(bc_seq) {
                                        if !bool_val.is_empty() && bool_val[0] != 0 {
                                            out.is_ca = 1;
                                        }
                                    }
                                }
                            }
                        }
                        let _ = &mut after_oid;
                    }
                }
            }
        }
    }

    out.valid = 1;
    0
}

const SHA256_K: [u32; 64] = [
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
];

fn sha256_compress(state: &mut [u32; 8], block: &[u8; 64]) {
    let mut w = [0u32; 64];
    for i in 0..16 {
        w[i] = u32::from_be_bytes([block[i * 4], block[i * 4 + 1], block[i * 4 + 2], block[i * 4 + 3]]);
    }
    for i in 16..64 {
        let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
        let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16].wrapping_add(s0).wrapping_add(w[i - 7]).wrapping_add(s1);
    }
    let [mut a, mut b, mut c, mut d, mut e, mut f, mut g, mut h] = *state;
    for i in 0..64 {
        let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
        let ch = (e & f) ^ ((!e) & g);
        let t1 = h.wrapping_add(s1).wrapping_add(ch).wrapping_add(SHA256_K[i]).wrapping_add(w[i]);
        let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
        let maj = (a & b) ^ (a & c) ^ (b & c);
        let t2 = s0.wrapping_add(maj);
        h = g;
        g = f;
        f = e;
        e = d.wrapping_add(t1);
        d = c;
        c = b;
        b = a;
        a = t1.wrapping_add(t2);
    }
    state[0] = state[0].wrapping_add(a);
    state[1] = state[1].wrapping_add(b);
    state[2] = state[2].wrapping_add(c);
    state[3] = state[3].wrapping_add(d);
    state[4] = state[4].wrapping_add(e);
    state[5] = state[5].wrapping_add(f);
    state[6] = state[6].wrapping_add(g);
    state[7] = state[7].wrapping_add(h);
}

#[no_mangle]
pub unsafe extern "C" fn trist_sha256(data_ptr: *const u8, len: usize, out_hash: *mut u8) {
    if out_hash.is_null() {
        return;
    }
    let data = if data_ptr.is_null() || len == 0 {
        &[][..]
    } else {
        core::slice::from_raw_parts(data_ptr, len)
    };
    let mut state: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    ];
    let mut block = [0u8; 64];
    let mut pos = 0usize;
    for &b in data {
        block[pos] = b;
        pos += 1;
        if pos == 64 {
            sha256_compress(&mut state, &block);
            pos = 0;
        }
    }
    block[pos] = 0x80;
    pos += 1;
    if pos > 56 {
        for b in &mut block[pos..64] {
            *b = 0;
        }
        sha256_compress(&mut state, &block);
        pos = 0;
    }
    for b in &mut block[pos..56] {
        *b = 0;
    }
    let bit_len = (data.len() as u64).wrapping_mul(8);
    block[56..64].copy_from_slice(&bit_len.to_be_bytes());
    sha256_compress(&mut state, &block);

    let out = core::slice::from_raw_parts_mut(out_hash, 32);
    for (i, word) in state.iter().enumerate() {
        out[i * 4..i * 4 + 4].copy_from_slice(&word.to_be_bytes());
    }
}

#[no_mangle]
pub unsafe extern "C" fn trist_hmac_sha256(
    key_ptr: *const u8,
    key_len: usize,
    msg_ptr: *const u8,
    msg_len: usize,
    out_mac: *mut u8,
) {
    if out_mac.is_null() {
        return;
    }
    let key = if key_ptr.is_null() || key_len == 0 {
        &[][..]
    } else {
        core::slice::from_raw_parts(key_ptr, key_len)
    };
    let msg = if msg_ptr.is_null() || msg_len == 0 {
        &[][..]
    } else {
        core::slice::from_raw_parts(msg_ptr, msg_len)
    };

    let mut k_block = [0u8; 64];
    if key.len() > 64 {
        let mut kh = [0u8; 32];
        trist_sha256(key.as_ptr(), key.len(), kh.as_mut_ptr());
        k_block[..32].copy_from_slice(&kh);
    } else {
        k_block[..key.len()].copy_from_slice(key);
    }

    let mut ipad = [0x36u8; 64];
    let mut opad = [0x5Cu8; 64];
    for i in 0..64 {
        ipad[i] ^= k_block[i];
        opad[i] ^= k_block[i];
    }

    let mut inner_state: [u32; 8] = [
        0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
        0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19,
    ];
    sha256_compress(&mut inner_state, &ipad);
    let mut blk = [0u8; 64];
    let mut pos = 0usize;
    for &b in msg {
        blk[pos] = b;
        pos += 1;
        if pos == 64 {
            sha256_compress(&mut inner_state, &blk);
            pos = 0;
        }
    }
    blk[pos] = 0x80;
    pos += 1;
    if pos > 56 {
        for b in &mut blk[pos..64] { *b = 0; }
        sha256_compress(&mut inner_state, &blk);
        pos = 0;
    }
    for b in &mut blk[pos..56] { *b = 0; }
    let inner_bits = ((64 + msg.len()) as u64).wrapping_mul(8);
    blk[56..64].copy_from_slice(&inner_bits.to_be_bytes());
    sha256_compress(&mut inner_state, &blk);

    let mut inner_digest = [0u8; 32];
    for (i, w) in inner_state.iter().enumerate() {
        inner_digest[i * 4..i * 4 + 4].copy_from_slice(&w.to_be_bytes());
    }

    let mut outer_buf = [0u8; 96];
    outer_buf[..64].copy_from_slice(&opad);
    outer_buf[64..96].copy_from_slice(&inner_digest);
    trist_sha256(outer_buf.as_ptr(), 96, out_mac);
}

#[no_mangle]
pub unsafe extern "C" fn trist_base64_encode(
    src_ptr: *const u8,
    src_len: usize,
    dst_ptr: *mut u8,
    dst_cap: usize,
    out_len: *mut usize,
) -> i32 {
    if !out_len.is_null() { *out_len = 0; }
    if dst_ptr.is_null() || dst_cap == 0 {
        return -1;
    }
    const TBL: &[u8; 64] = b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    let src = if src_ptr.is_null() || src_len == 0 {
        &[][..]
    } else {
        core::slice::from_raw_parts(src_ptr, src_len)
    };
    let dst = core::slice::from_raw_parts_mut(dst_ptr, dst_cap);
    let mut di = 0usize;
    let mut si = 0usize;
    while si < src.len() {
        if di + 5 > dst_cap {
            return -1;
        }
        let b0 = src[si] as u32;
        let b1 = if si + 1 < src.len() { src[si + 1] as u32 } else { 0 };
        let b2 = if si + 2 < src.len() { src[si + 2] as u32 } else { 0 };
        let triple = (b0 << 16) | (b1 << 8) | b2;
        dst[di] = TBL[((triple >> 18) & 0x3F) as usize];
        dst[di + 1] = TBL[((triple >> 12) & 0x3F) as usize];
        dst[di + 2] = if si + 1 < src.len() { TBL[((triple >> 6) & 0x3F) as usize] } else { b'=' };
        dst[di + 3] = if si + 2 < src.len() { TBL[(triple & 0x3F) as usize] } else { b'=' };
        di += 4;
        si += 3;
    }
    if di < dst_cap {
        dst[di] = 0;
    }
    if !out_len.is_null() { *out_len = di; }
    0
}

#[no_mangle]
pub unsafe extern "C" fn trist_base64_decode(
    src_ptr: *const u8,
    src_len: usize,
    dst_ptr: *mut u8,
    dst_cap: usize,
    out_len: *mut usize,
) -> i32 {
    if !out_len.is_null() { *out_len = 0; }
    if src_ptr.is_null() || dst_ptr.is_null() {
        return -1;
    }
    let src = core::slice::from_raw_parts(src_ptr, src_len);
    let dst = core::slice::from_raw_parts_mut(dst_ptr, dst_cap);
    let mut val = 0u32;
    let mut bits = 0u32;
    let mut di = 0usize;
    for &c in src {
        if c == b'=' || c == b'\r' || c == b'\n' || c == b' ' {
            continue;
        }
        let d = match c {
            b'A'..=b'Z' => (c - b'A') as u32,
            b'a'..=b'z' => (c - b'a' + 26) as u32,
            b'0'..=b'9' => (c - b'0' + 52) as u32,
            b'+' => 62,
            b'/' => 63,
            _ => return -1,
        };
        val = (val << 6) | d;
        bits += 6;
        if bits >= 8 {
            bits -= 8;
            if di >= dst_cap {
                return -1;
            }
            dst[di] = ((val >> bits) & 0xFF) as u8;
            di += 1;
        }
    }
    if !out_len.is_null() { *out_len = di; }
    0
}

#[no_mangle]
pub unsafe extern "C" fn trist_fnv1a_64(data_ptr: *const u8, len: usize) -> u64 {
    let mut h: u64 = 0xcbf29ce484222325;
    if data_ptr.is_null() || len == 0 {
        return h;
    }
    let data = core::slice::from_raw_parts(data_ptr, len);
    for &b in data {
        h ^= b as u64;
        h = h.wrapping_mul(0x100000001b3);
    }
    h
}
