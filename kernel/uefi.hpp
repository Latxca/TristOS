// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#pragma once

#include "fs.hpp"
#include <cstddef>
#include <cstdint>

namespace trist::uefi {

inline constexpr uint64_t kEfiSuccess = 0;
inline constexpr uint32_t kEfiVarNonVolatile = 0x00000001u;
inline constexpr uint32_t kEfiVarBootServiceAccess = 0x00000002u;
inline constexpr uint32_t kEfiVarRuntimeAccess = 0x00000004u;

struct Guid {
    uint32_t data1;
    uint16_t data2;
    uint16_t data3;
    uint8_t data4[8];
};

// EFI_GLOBAL_VARIABLE: {8BE4DF61-93CA-11D2-AA0D-00E098032B8C}
inline constexpr Guid kEfiGlobalVariableGuid{
    0x8be4df61u, 0x93cau, 0x11d2u,
    {0xaau, 0x0du, 0x00u, 0xe0u, 0x98u, 0x03u, 0x2bu, 0x8cu}
};

struct TableHeader {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
};

using EfiStatus = uint64_t;
using EfiHandle = void*;

using GetVariableFn = EfiStatus(__attribute__((ms_abi)) *)(
    const char16_t* variable_name,
    const Guid* vendor_guid,
    uint32_t* attributes,
    size_t* data_size,
    void* data
);

using ExitBootServicesFn = EfiStatus(__attribute__((ms_abi)) *)(
    EfiHandle image_handle,
    size_t map_key
);

struct RuntimeServices {
    TableHeader hdr;
    void* get_time;
    void* set_time;
    void* get_wakeup_time;
    void* set_wakeup_time;
    void* set_virtual_address_map;
    void* convert_pointer;
    GetVariableFn get_variable;
    void* get_next_variable_name;
    void* set_variable;
    void* get_next_high_mono_count;
    void* reset_system;
    void* update_capsule;
    void* query_capsule_capabilities;
    void* query_variable_info;
};

struct SystemTable {
    TableHeader hdr;
    const char16_t* firmware_vendor;
    uint32_t firmware_revision;
    EfiHandle console_in_handle;
    void* con_in;
    EfiHandle console_out_handle;
    void* con_out;
    EfiHandle standard_error_handle;
    void* std_err;
    RuntimeServices* runtime_services;
    void* boot_services;
    size_t number_of_table_entries;
    void* configuration_table;
};

struct SecureBootStatus {
    bool queried = false;
    bool secure_boot_enabled = false;
    bool setup_mode = false;
};

struct FsSignatureVerifyContext {
    fs::Volume* volume = nullptr;
    const char* file_path = nullptr;
};

using ImageVerifyFn = bool (*)(const uint8_t* image_bytes, size_t image_size, void* user_ctx);

SecureBootStatus query_secure_boot(SystemTable* system_table);
bool verify_fs_image_signature(const uint8_t* image_bytes, size_t image_size, void* user_ctx);
bool enforce_image_policy(const SecureBootStatus& sb,
                          const uint8_t* image_bytes,
                          size_t image_size,
                          ImageVerifyFn verify_fn,
                          void* user_ctx,
                          bool allow_unsigned_when_sb_off = true);

} // namespace trist::uefi
