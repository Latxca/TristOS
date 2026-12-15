// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "uefi.hpp"
#include "uefi_boot.hpp"
#include <cstddef>
#include <cstdint>

namespace {

constexpr uint64_t kEfiBufferTooSmall = 0x8000000000000005ULL;
constexpr uintptr_t kKernelEntryAddr = 0x100000ULL;
constexpr size_t kMaxKernelLoadBytes = 393216;
constexpr uint64_t kEfiFileModeRead = 0x0000000000000001ULL;

// EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID: {9042A9DE-23DC-4A38-96FB-7ADED080516A}
constexpr trist::uefi::Guid kEfiGopGuid{
    0x9042a9deu, 0x23dcu, 0x4a38u,
    {0x96u, 0xfbu, 0x7au, 0xdeu, 0xd0u, 0x80u, 0x51u, 0x6au}
};

// EFI_LOADED_IMAGE_PROTOCOL_GUID: {5B1B31A1-9562-11D2-8E3F-00A0C969723B}
constexpr trist::uefi::Guid kEfiLoadedImageGuid{
    0x5b1b31a1u, 0x9562u, 0x11d2u,
    {0x8eu, 0x3fu, 0x00u, 0xa0u, 0xc9u, 0x69u, 0x72u, 0x3bu}
};

// EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID: {964E5B22-6459-11D2-8E39-00A0C969723B}
constexpr trist::uefi::Guid kEfiSimpleFsGuid{
    0x964e5b22u, 0x6459u, 0x11d2u,
    {0x8eu, 0x39u, 0x00u, 0xa0u, 0xc9u, 0x69u, 0x72u, 0x3bu}
};

// SMBIOS3_TABLE_GUID / SMBIOS_TABLE_GUID
constexpr trist::uefi::Guid kSmbios3TableGuid{
    0xf2fd1544u, 0x9794u, 0x4a2cu,
    {0x99u, 0x2eu, 0xe5u, 0xbbu, 0xcfu, 0x20u, 0xe3u, 0x94u}
};

constexpr trist::uefi::Guid kSmbiosTableGuid{
    0xeb9d2d31u, 0x2d88u, 0x11d3u,
    {0x9au, 0x16u, 0x00u, 0x90u, 0x27u, 0x3fu, 0xc1u, 0x4du}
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

using EfiHandleProtocolFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    trist::uefi::EfiHandle handle,
    const trist::uefi::Guid* protocol,
    void** interface
);

struct FileProtocol;
using EfiOpenVolumeFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    void* this_ptr,
    FileProtocol** root
);

using EfiFileOpenFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    FileProtocol* this_ptr,
    FileProtocol** new_handle,
    const char16_t* file_name,
    uint64_t open_mode,
    uint64_t attributes
);

using EfiFileCloseFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(FileProtocol* this_ptr);

using EfiFileReadFn = trist::uefi::EfiStatus(__attribute__((ms_abi)) *)(
    FileProtocol* this_ptr,
    size_t* buffer_size,
    void* buffer
);

struct FileProtocol {
    uint64_t revision;
    EfiFileOpenFn open;
    EfiFileCloseFn close;
    void* del;
    EfiFileReadFn read;
};

struct SimpleFileSystemProtocol {
    uint64_t revision;
    EfiOpenVolumeFn open_volume;
};

struct LoadedImageProtocol {
    uint32_t revision;
    trist::uefi::EfiHandle parent_handle;
    void* system_table;
    trist::uefi::EfiHandle device_handle;
};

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
    EfiHandleProtocolFn handle_protocol;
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

struct ConfigurationTableEntry {
    trist::uefi::Guid vendor_guid;
    void* vendor_table;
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
    size_t number_of_table_entries;
    ConfigurationTableEntry* configuration_table;
};

constexpr trist::uefi::Guid kAcpi20TableGuid{
    0x8868e871u, 0xe4f1u, 0x11d3u,
    {0xbcu, 0x22u, 0x00u, 0x80u, 0xc7u, 0x3cu, 0x88u, 0x81u}
};

constexpr trist::uefi::Guid kAcpi10TableGuid{
    0xeb9d2d30u, 0x2d88u, 0x11d3u,
    {0x9au, 0x16u, 0x00u, 0x90u, 0x27u, 0x3fu, 0xc1u, 0x4du}
};

bool guid_eq(const trist::uefi::Guid& a, const trist::uefi::Guid& b) {
    if (a.data1 != b.data1 || a.data2 != b.data2 || a.data3 != b.data3) return false;
    for (int i = 0; i < 8; ++i) if (a.data4[i] != b.data4[i]) return false;
    return true;
}

uint64_t probe_acpi_rsdp(ExtendedSystemTable* st) {
    if (!st || !st->configuration_table) return 0;
    uint64_t acpi1 = 0;
    for (size_t i = 0; i < st->number_of_table_entries; ++i) {
        const auto& e = st->configuration_table[i];
        if (guid_eq(e.vendor_guid, kAcpi20TableGuid)) {
            return reinterpret_cast<uint64_t>(e.vendor_table);
        }
        if (guid_eq(e.vendor_guid, kAcpi10TableGuid)) {
            acpi1 = reinterpret_cast<uint64_t>(e.vendor_table);
        }
    }
    return acpi1;
}

uint64_t probe_smbios_table(ExtendedSystemTable* st) {
    if (!st || !st->configuration_table) return 0;
    uint64_t smbios1 = 0;
    for (size_t i = 0; i < st->number_of_table_entries; ++i) {
        const auto& e = st->configuration_table[i];
        if (guid_eq(e.vendor_guid, kSmbios3TableGuid)) {
            return reinterpret_cast<uint64_t>(e.vendor_table);
        }
        if (guid_eq(e.vendor_guid, kSmbiosTableGuid)) {
            smbios1 = reinterpret_cast<uint64_t>(e.vendor_table);
        }
    }
    return smbios1;
}

static uint8_t g_mem_map_buf[32768] __attribute__((aligned(16)));
static trist::uefi::BootInfo g_boot_info{};

size_t try_load_kernel_from_esp(trist::uefi::EfiHandle image_handle, BootServices* bs, SimpleTextOutputProtocol* con_out) {
    if (!bs || !bs->handle_protocol) return 0;

    void* loaded_raw = nullptr;
    if (bs->handle_protocol(image_handle, &kEfiLoadedImageGuid, &loaded_raw) != trist::uefi::kEfiSuccess || !loaded_raw) {
        return 0;
    }
    auto* loaded = static_cast<LoadedImageProtocol*>(loaded_raw);
    if (!loaded->device_handle) return 0;

    void* fs_raw = nullptr;
    if (bs->handle_protocol(loaded->device_handle, &kEfiSimpleFsGuid, &fs_raw) != trist::uefi::kEfiSuccess || !fs_raw) {
        return 0;
    }
    auto* sfs = static_cast<SimpleFileSystemProtocol*>(fs_raw);
    FileProtocol* root = nullptr;
    if (!sfs->open_volume || sfs->open_volume(sfs, &root) != trist::uefi::kEfiSuccess || !root || !root->open) {
        return 0;
    }

    static constexpr const char16_t* kKernelPaths[] = {
        u"\\EFI\\TRISTOS\\KERNEL.BIN",
        u"\\EFI\\BOOT\\KERNEL.BIN",
        u"\\KERNEL.BIN"
    };

    for (const char16_t* path : kKernelPaths) {
        FileProtocol* file = nullptr;
        if (root->open(root, &file, path, kEfiFileModeRead, 0) == trist::uefi::kEfiSuccess && file) {
            size_t read_size = kMaxKernelLoadBytes;
            const auto st = file->read(file, &read_size, reinterpret_cast<void*>(kKernelEntryAddr));
            if (file->close) file->close(file);
            if (root->close) root->close(root);
            if (st == trist::uefi::kEfiSuccess && read_size > 0) {
                efi_print(con_out, u"Loaded TristOS kernel image from ESP.\r\n");
                return read_size;
            }
            return 0;
        }
    }

    if (root->close) root->close(root);
    return 0;
}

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

    const size_t loaded_kernel_bytes = try_load_kernel_from_esp(image_handle, bs, con_out);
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
    g_boot_info.kernel_size = loaded_kernel_bytes;
    g_boot_info.acpi_rsdp_addr = probe_acpi_rsdp(system_table);
    g_boot_info.smbios_addr = probe_smbios_table(system_table);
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
