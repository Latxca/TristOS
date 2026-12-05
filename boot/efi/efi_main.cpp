// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "uefi.hpp"
#include "uefi_boot.hpp"
#include <cstddef>
#include <cstdint>

namespace {

constexpr uint64_t kEfiBufferTooSmall = 0x8000000000000005ULL;
constexpr uintptr_t kKernelEntryAddr = 0x100000ULL;

using EfiTextOutFn = Trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    void* this_ptr,
    const char16_t* string
);

using EfiGetMemoryMapFn = Trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    size_t* memory_map_size,
    void* memory_map,
    size_t* map_key,
    size_t* descriptor_size,
    uint32_t* descriptor_version
);

struct SimpleTextOutputProtocol {
    void* reset;
    EfiTextOutFn output_string;
};

struct BootServices {
    Trist::uefi::TableHeader hdr;
    void* raise_tpl;
    void* restore_tpl;
    void* allocate_pages;
    void* free_pages;
    EfiGetMemoryMapFn get_memory_map;
    void* allocate_pool;
    void* free_pool;
    void* create_event;
    void* set_timer;
    void* wait_for_event;
    void* signal_event;
    void* close_event;
    void* check_event;
    void* install_protocol_interface;
    void* reinstall_protocol_interface;
    void* uninstall_protocol_interface;
    void* handle_protocol;
    void* reserved;
    void* register_protocol_notify;
    void* locate_handle;
    void* handle_protocol_ex;
    void* locate_device_path;
    void* install_configuration_table;
    void* load_image;
    void* start_image;
    void* exit;
    void* unload_image;
    Trist::uefi::ExitBootServicesFn exit_boot_services;
};

struct ExtendedSystemTable {
    Trist::uefi::TableHeader hdr;
    const char16_t* firmware_vendor;
    uint32_t firmware_revision;
    Trist::uefi::EfiHandle console_in_handle;
    void* con_in;
    Trist::uefi::EfiHandle console_out_handle;
    SimpleTextOutputProtocol* con_out;
    Trist::uefi::EfiHandle standard_error_handle;
    void* std_err;
    Trist::uefi::RuntimeServices* runtime_services;
    BootServices* boot_services;
};

static uint8_t g_mem_map_buf[8192] __attribute__((aligned(16)));
static Trist::uefi::BootInfo g_boot_info{};

void efi_print(SimpleTextOutputProtocol* con_out, const char16_t* msg) {
    if (con_out && con_out->output_string && msg) {
        con_out->output_string(con_out, msg);
    }
}

bool verify_tristos_image(const uint8_t* bytes, size_t size, void* /*ctx*/) {
    return (bytes != nullptr && size > 0);
}

bool fetch_memory_map(BootServices* bs, Trist::uefi::MemoryMapInfo* out_map) {
    if (!bs || !bs->get_memory_map || !out_map) {
        return false;
    }

    size_t map_size = sizeof(g_mem_map_buf);
    size_t map_key = 0;
    size_t desc_size = 0;
    uint32_t desc_version = 0;

    Trist::uefi::EfiStatus st = bs->get_memory_map(
        &map_size, g_mem_map_buf, &map_key, &desc_size, &desc_version
    );
    if (st != Trist::uefi::kEfiSuccess && st != kEfiBufferTooSmall) {
        return false;
    }

    out_map->descriptors = g_mem_map_buf;
    out_map->map_size = map_size;
    out_map->map_key = map_key;
    out_map->descriptor_size = desc_size;
    out_map->descriptor_version = desc_version;
    return true;
}

__attribute__((noreturn)) void jump_to_kernel_with_boot_info(
    uintptr_t entry_addr,
    const Trist::uefi::BootInfo* boot_info
) {
    // Pass BootInfo* in RDI (System V AMD64 ABI arg1) while ensuring SysV RDI/RSI/RDX/RCX/R8/R9
    // are used cleanly even though EFI callers use MS ABI.
    __asm__ volatile(
        "mov %[info], %%rdi\n\t"
        "jmp *%[entry]\n\t"
        :
        : [info] "r"(boot_info), [entry] "r"(entry_addr)
        : "rdi", "memory"
    );
    __builtin_unreachable();
}

} // namespace

extern "C" Trist::uefi::EfiStatus __attribute__((ms_abi)) efi_main(
    Trist::uefi::EfiHandle image_handle,
    ExtendedSystemTable* system_table
) {
    auto* con_out = system_table ? system_table->con_out : nullptr;
    auto* bs = system_table ? system_table->boot_services : nullptr;

    efi_print(con_out, u"TristOS UEFI Bootloader starting...\r\n");

    auto* base_sys_table = reinterpret_cast<Trist::uefi::SystemTable*>(system_table);
    Trist::uefi::SecureBootStatus sb = Trist::uefi::query_secure_boot(base_sys_table);

    if (sb.secure_boot_enabled) {
        efi_print(con_out, u"Secure Boot: ENABLED\r\n");
    } else if (sb.queried) {
        efi_print(con_out, u"Secure Boot: DISABLED\r\n");
    } else {
        efi_print(con_out, u"Secure Boot: UNKNOWN\r\n");
    }

    const auto* kernel_ptr = reinterpret_cast<const uint8_t*>(kKernelEntryAddr);
    constexpr size_t kProbeBytes = 4096;
    if (!Trist::uefi::enforce_image_policy(
            sb, kernel_ptr, kProbeBytes, verify_tristos_image, nullptr, true)) {
        efi_print(con_out, u"Secure Boot policy rejected image.\r\n");
        return 0x800000000000001AULL; // EFI_SECURITY_VIOLATION
    }

    if (!bs || !bs->get_memory_map || !bs->exit_boot_services) {
        efi_print(con_out, u"UEFI Boot Services unavailable.\r\n");
        return 0x8000000000000007ULL; // EFI_DEVICE_ERROR
    }

    g_boot_info = Trist::uefi::BootInfo{};
    g_boot_info.magic = Trist::uefi::kBootInfoMagic;
    g_boot_info.version = Trist::uefi::kBootInfoVersion;
    g_boot_info.secure_boot = sb;
    g_boot_info.kernel_entry_addr = kKernelEntryAddr;

    if (!fetch_memory_map(bs, &g_boot_info.memory_map)) {
        efi_print(con_out, u"Failed to query UEFI memory map.\r\n");
        return 0x8000000000000007ULL;
    }

    Trist::uefi::EfiStatus st = bs->exit_boot_services(image_handle, g_boot_info.memory_map.map_key);
    if (st != Trist::uefi::kEfiSuccess) {
        if (fetch_memory_map(bs, &g_boot_info.memory_map)) {
            st = bs->exit_boot_services(image_handle, g_boot_info.memory_map.map_key);
        }
    }

    if (st != Trist::uefi::kEfiSuccess) {
        return st;
    }

    jump_to_kernel_with_boot_info(kKernelEntryAddr, &g_boot_info);
}
