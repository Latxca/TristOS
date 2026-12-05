// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "uefi.hpp"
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

void efi_print(SimpleTextOutputProtocol* con_out, const char16_t* msg) {
    if (con_out && con_out->output_string && msg) {
        con_out->output_string(con_out, msg);
    }
}

// Placeholder signature check hook: replace with real digest/signature verification.
bool verify_tristos_image(const uint8_t* bytes, size_t size, void* /*ctx*/) {
    return (bytes != nullptr && size > 0);
}

using KernelEntryFn = void (*)();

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

    // Verify kernel image against Secure Boot policy before exiting boot services.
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

    static uint8_t mem_map_buf[8192] __attribute__((aligned(16)));
    size_t map_size = sizeof(mem_map_buf);
    size_t map_key = 0;
    size_t desc_size = 0;
    uint32_t desc_version = 0;

    Trist::uefi::EfiStatus st = bs->get_memory_map(
        &map_size, mem_map_buf, &map_key, &desc_size, &desc_version
    );
    if (st != Trist::uefi::kEfiSuccess && st != kEfiBufferTooSmall) {
        efi_print(con_out, u"Failed to query UEFI memory map.\r\n");
        return st;
    }

    st = bs->exit_boot_services(image_handle, map_key);
    if (st != Trist::uefi::kEfiSuccess) {
        // Retry once with refreshed map_key if firmware modified the map.
        map_size = sizeof(mem_map_buf);
        st = bs->get_memory_map(
            &map_size, mem_map_buf, &map_key, &desc_size, &desc_version
        );
        if (st == Trist::uefi::kEfiSuccess) {
            st = bs->exit_boot_services(image_handle, map_key);
        }
    }

    if (st != Trist::uefi::kEfiSuccess) {
        return st;
    }

    auto* kernel_entry = reinterpret_cast<KernelEntryFn>(kKernelEntryAddr);
    kernel_entry();

    for (;;) {
        __asm__ volatile("hlt");
    }
}
