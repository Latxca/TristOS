// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstddef>
#include <cstdint>

namespace trist::fs { struct Volume; }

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
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t entry_offset;
    uint32_t image_size;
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

using TexeEntryFn = int32_t (*)(const InvokeArgs* args);

using TexeLoadFn = bool (*)(const char* path_or_name,
                           const uint8_t** out_bytes,
                           size_t* out_size,
                           void* context);

void init(TexeLoadFn loader = nullptr, void* loader_context = nullptr);
void init_with_volume(trist::fs::Volume* vol);

Status register_texe(const char* name_or_path, TexeEntryFn entry, const TexeHeader* header = nullptr);
Status unregister_texe(const char* name_or_path);

InvokeResult invoke_image(const uint8_t* image_bytes, size_t image_size, const InvokeArgs* args = nullptr);
InvokeResult invoke(const char* name_or_path, const InvokeArgs* args = nullptr);

const char* status_to_string(Status status);

} // namespace trist::invoker
