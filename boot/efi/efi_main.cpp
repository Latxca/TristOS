// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "uefi.hpp"
#include "uefi_boot.hpp"
#include <cstddef>
#include <cstdint>

namespace {

constexpr uint64_t kEfiBufferTooSmall = 0x8000000000000005ULL;
constexpr uintptr_t kKernelEntryAddr = 0x100000ULL;

// EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID: {9042A9DE-23DC-4A38-96FB-7ADED080516A}
constexpr trist::uefi::Guid kEfiGopGuid{
    0x9042a9deu, 0x23dcu, 0x4a38u,
    {0x96u, 0xfbu, 0x7au, 0xdeu, 0xd0u, 0x80u, 0x51u, 0x6au}
};

using EfiTextOutFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    void* this_ptr,
    const char16_t* string
);

using EfiGetMemoryMapFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    size_t* memory_map_size,
    void* memory_map,
    size_t* map_key,
    size_t* descriptor_size,
    uint32_t* descriptor_version
);

using EfiLocateProtocolFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    const trist::uefi::Guid* protocol,
    void* registration,
    void** interface
);

struct SimpleTextOutputProtocol {
    void* reset;
    EfiTextOutFn output_string;
};

struct GopModeInformation {
    uint32_t version;
    uint32_t horizontal_resolution;
    uint32_t vertical_resolution;
    uint32_t pixel_format;
    uint32_t pixel_bitmask[4];
    uint32_t pixels_per_scanline;
};

struct GopMode {
    uint32_t max_mode;
    uint32_t mode;
    GopModeInformation* info;
    size_t size_of_info;
    uint64_t frame_buffer_base;
    size_t frame_buffer_size;
};

struct GraphicsOutputProtocol {
    void* query_mode;
    void* set_mode;
    void* blt;
    GopMode* mode;
};

struct BootServices {
    trist::uefi::TableHeader hdr;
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
    trist::uefi::ExitBootServicesFn exit_boot_services;
    void* get_next_monotonic_count;
    void* stall;
    void* set_watchdog_timer;
    void* connect_controller;
    void* disconnect_controller;
    void* open_protocol;
    void* close_protocol;
    void* open_protocol_information;
    void* protocols_per_handle;
    void* locate_handle_buffer;
    EfiLocateProtocolFn locate_protocol;
};

struct ExtendedSystemTable {
    trist::uefi::TableHeader hdr;
    const char16_t* firmware_vendor;
    uint32_t firmware_revision;
    trist::uefi::EfiHandle console_in_handle;
    void* con_in;
    trist::uefi::EfiHandle console_out_handle;
    SimpleTextOutputProtocol* con_out;
    trist::uefi::EfiHandle standard_error_handle;
    void* std_err;
    trist::uefi::RuntimeServices* runtime_services;
    BootServices* boot_services;
};

static uint8_t g_mem_map_buf[8192] __attribute__((aligned(16)));
static trist::uefi::BootInfo g_boot_info{};

void efi_print(SimpleTextOutputProtocol* con_out, const char16_t* msg) {
    if (con_out && con_out->output_string && msg) {
        con_out->output_string(con_out, msg);
    }
}

bool verify_tristos_image(const uint8_t* bytes, size_t size, void* /*ctx*/) {
    return (bytes != nullptr && size > 0);
}

void probe_gop(BootServices* bs, trist::uefi::FramebufferInfo* out_fb) {
    if (!bs || !bs->locate_protocol || !out_fb) {
        return;
    }
    void* raw_gop = nullptr;
    if (bs->locate_protocol(&kEfiGopGuid, nullptr, &raw_gop) != trist::uefi::kEfiSuccess || !raw_gop) {
        return;
    }
    auto* gop = static_cast<GraphicsOutputProtocol*>(raw_gop);
    if (!gop->mode || !gop->mode->info) {
        return;
    }
    out_fb->base_addr = gop->mode->frame_buffer_base;
    out_fb->buffer_size = static_cast<uint64_t>(gop->mode->frame_buffer_size);
    out_fb->width = gop->mode->info->horizontal_resolution;
    out_fb->height = gop->mode->info->vertical_resolution;
    out_fb->pixels_per_scanline = gop->mode->info->pixels_per_scanline;
    out_fb->pixel_format = gop->mode->info->pixel_format;
}

bool fetch_memory_map(BootServices* bs, trist::uefi::MemoryMapInfo* out_map) {
    if (!bs || !bs->get_memory_map || !out_map) {
        return false;
    }

    size_t map_size = sizeof(g_mem_map_buf);
    size_t map_key = 0;
    size_t desc_size = 0;
    uint32_t desc_version = 0;

    trist::uefi::EfiStatus st = bs->get_memory_map(
        &map_size, g_mem_map_buf, &map_key, &desc_size, &desc_version
    );
    if (st != trist::uefi::kEfiSuccess && st != kEfiBufferTooSmall) {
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
    const trist::uefi::BootInfo* boot_info
) {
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

extern "C" trist::uefi::EfiStatus __attribute__((ms_abi)) efi_main(
    trist::uefi::EfiHandle image_handle,
    ExtendedSystemTable* system_table
) {
    auto* con_out = system_table ? system_table->con_out : nullptr;
    auto* bs = system_table ? system_table->boot_services : nullptr;

    efi_print(con_out, u"TristOS UEFI Bootloader starting...\r\n");

    auto* base_sys_table = reinterpret_cast<trist::uefi::SystemTable*>(system_table);
    trist::uefi::SecureBootStatus sb = trist::uefi::query_secure_boot(base_sys_table);

    if (sb.secure_boot_enabled) {
        efi_print(con_out, u"Secure Boot: ENABLED\r\n");
    } else if (sb.queried) {
        efi_print(con_out, u"Secure Boot: DISABLED\r\n");
    } else {
        efi_print(con_out, u"Secure Boot: UNKNOWN\r\n");
    }

    const auto* kernel_ptr = reinterpret_cast<const uint8_t*>(kKernelEntryAddr);
    constexpr size_t kProbeBytes = 4096;
    if (!trist::uefi::enforce_image_policy(
            sb, kernel_ptr, kProbeBytes, verify_tristos_image, nullptr, true)) {
        efi_print(con_out, u"Secure Boot policy rejected image.\r\n");
        return 0x800000000000001AULL; // EFI_SECURITY_VIOLATION
    }

    if (!bs || !bs->get_memory_map || !bs->exit_boot_services) {
        efi_print(con_out, u"UEFI Boot Services unavailable.\r\n");
        return 0x8000000000000007ULL; // EFI_DEVICE_ERROR
    }

    g_boot_info = trist::uefi::BootInfo{};
    g_boot_info.magic = trist::uefi::kBootInfoMagic;
    g_boot_info.version = trist::uefi::kBootInfoVersion;
    g_boot_info.secure_boot = sb;
    g_boot_info.kernel_entry_addr = kKernelEntryAddr;
    probe_gop(bs, &g_boot_info.framebuffer);

    if (!fetch_memory_map(bs, &g_boot_info.memory_map)) {
        efi_print(con_out, u"Failed to query UEFI memory map.\r\n");
        return 0x8000000000000007ULL;
    }

    trist::uefi::EfiStatus st = bs->exit_boot_services(image_handle, g_boot_info.memory_map.map_key);
    if (st != trist::uefi::kEfiSuccess) {
        if (fetch_memory_map(bs, &g_boot_info.memory_map)) {
            st = bs->exit_boot_services(image_handle, g_boot_info.memory_map.map_key);
        }
    }

    if (st != trist::uefi::kEfiSuccess) {
        return st;
    }

    jump_to_kernel_with_boot_info(kKernelEntryAddr, &g_boot_info);
}
