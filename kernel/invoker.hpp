// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstddef>
#include <cstdint>

namespace trist::invoker {

inline constexpr uint32_t kTexeMagic = 0x45584554u; // "TEXE" little-endian
inline constexpr size_t kMaxNameLen = 64;
inline constexpr size_t kMaxArgCount = 8;
inline constexpr size_t kMaxRegisteredApps = 64;

enum class Status : int32_t {
    Ok = 0,
    InvalidArg = -1,
    NotFound = -2,
    BadMagic = -3,
    BadEntry = -4,
    RegistryFull = -5,
    Faulted = -6,
};

struct TexeHeader {
    uint32_t magic;        // Must equal kTexeMagic ("TEXE")
    uint16_t version;      // .texe format version (e.g. 1)
    uint16_t flags;        // System / background / GUI / console flags
    uint32_t entry_offset; // Byte offset from start of image to entry code (if raw image)
    uint32_t image_size;   // Total byte length of .texe payload
};

struct InvokeArgs {
    uint32_t argc = 0;
    const char* argv[kMaxArgCount]{};
    uint64_t user_data = 0;
};

struct InvokeResult {
    Status status = Status::Ok;
    int32_t exit_code = 0;
    bool handled = false;
};

// Native/kernel-linked .texe entry signature:
// Receives argument struct and returns an application exit code.
using TexeEntryFn = int32_t (*)(const InvokeArgs* args);

// Optional loader callback so the invoker can pull raw .texe bytes from fs / disk
// when a path or app name is invoked on demand.
using TexeLoadFn = bool (*)(const char* path_or_name,
                           const uint8_t** out_bytes,
                           size_t* out_size,
                           void* context);

void init(TexeLoadFn loader = nullptr, void* loader_context = nullptr);

// Register a .texe entry point by name/path (e.g. "T:/System/locksystem.texe" or "locksystem.texe")
Status register_texe(const char* name_or_path, TexeEntryFn entry, const TexeHeader* header = nullptr);
Status unregister_texe(const char* name_or_path);

// Invoke a .texe directly from an in-memory .texe byte buffer (validates TexeHeader)
InvokeResult invoke_image(const uint8_t* image_bytes, size_t image_size, const InvokeArgs* args = nullptr);

// Invoke a .texe by name or path:
// 1) Checks registered .texe entry table
// 2) Falls back to TexeLoadFn if provided, validates TexeHeader, and executes if entry is present
InvokeResult invoke(const char* name_or_path, const InvokeArgs* args = nullptr);

const char* status_to_string(Status status);

#include "fs.hpp"
#include "invoker.hpp"

namespace {

// Static staging buffer for loading a .texe image from trist::fs without heap allocation.
// Adjust size if your .texe payloads grow larger.
constexpr size_t kMaxTexeImageBytes = 32 * 1024;
uint8_t g_texe_load_buf[kMaxTexeImageBytes];

bool load_texe_from_fs(const char* path_or_name,
                       const uint8_t** out_bytes,
                       size_t* out_size,
                       void* context) {
    if (!path_or_name || !out_bytes || !out_size || !context) {
        return false;
    }

    auto* vol = static_cast<trist::fs::Volume*>(context);
    if (!vol || !vol->mounted) {
        return false;
    }

    const trist::fs::FileRecord* rec = trist::fs::find_path(vol, path_or_name);
    if (!rec || !rec->in_use) {
        return false;
    }
    if (rec->size_bytes == 0 || rec->size_bytes > kMaxTexeImageBytes) {
        return false;
    }

    size_t bytes_read = 0;
    trist::fs::Status st = trist::fs::read_file_bytes(
        vol,
        path_or_name,
        0,
        static_cast<size_t>(rec->size_bytes),
        g_texe_load_buf,
        &bytes_read
    );
    if (st != trist::fs::Status::Ok || bytes_read != static_cast<size_t>(rec->size_bytes)) {
        return false;
    }

    *out_bytes = g_texe_load_buf;
    *out_size = bytes_read;
    return true;
}

} // namespace trist::invoker
