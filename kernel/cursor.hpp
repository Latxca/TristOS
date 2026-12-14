// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"

#include <stddef.h>
#include <stdint.h>

namespace trist::cursor {

inline constexpr uint32_t kTcurMagic = 0x52554354u; // "TCUR" little-endian
inline constexpr uint16_t kTcurVersion1 = 1u;

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    BadMagic,
    UnsupportedVersion,
    TruncatedData,
    BufferTooSmall
};

struct Header {
    uint32_t magic;
    uint16_t version;
    uint16_t header_size;
    uint32_t width;
    uint32_t height;
    uint32_t hotspot_x;
    uint32_t hotspot_y;
    uint32_t frame_count;
    uint32_t frame_delay_ms;
} __attribute__((packed));

struct ParsedCursor {
    uint32_t width;
    uint32_t height;
    uint32_t hotspot_x;
    uint32_t hotspot_y;
    uint32_t frame_count;
    uint32_t frame_delay_ms;
    const uint32_t* pixels;
    size_t pixel_count;
};

Status parse_buffer(const uint8_t* data, size_t size, ParsedCursor* out_cursor);
Status load_from_volume(trist::fs::Volume* vol, const char* path, ParsedCursor* out_cursor);
void release_cursor(ParsedCursor* cursor);
const char* status_to_string(Status status);

} // namespace trist::cursor
