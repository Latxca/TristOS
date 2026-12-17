// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::pe {

inline constexpr uint16_t kDosMagic = 0x5A4Du;       // "MZ"
inline constexpr uint32_t kNtMagic = 0x00004550u;    // "PE\0\0"
inline constexpr uint16_t kMachineAmd64 = 0x8664u;
inline constexpr uint16_t kOptMagicPe64 = 0x020Bu;

enum class Status : uint8_t {
    Ok = 0,
    InvalidArg,
    NotFound,
    KeyLocked,
    BadDosHeader,
    BadPeHeader,
    UnsupportedMachine,
    TooLarge,
    MapFailed,
    Faulted
};

struct PeImageInfo {
    bool valid;
    uint16_t machine;
    uint16_t section_count;
    uint64_t image_base;
    uint32_t size_of_image;
    uint32_t entry_rva;
    uint32_t import_dir_rva;
    uint32_t reloc_dir_rva;
    uint16_t subsystem;
    uint32_t imported_dlls;
    uint32_t imported_funcs;
};

bool is_pe_buffer(const uint8_t* data, size_t size);
Status inspect_file(trist::fs::Volume* vol, const char* path, PeImageInfo* out_info);
Status execute_pe64(trist::fs::Volume* vol,
                    const char* path,
                    void* proc_table_ptr,
                    uint32_t uid,
                    uint32_t gid,
                    int32_t* out_exit_code);
const char* status_to_string(Status status);

} // namespace trist::pe
