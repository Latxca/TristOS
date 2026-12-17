// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "invoker.hpp"
#include "fs.hpp"
#include "kernel.hpp"
#include "pe_loader.hpp"
#include "texe.hpp"

namespace trist::invoker {
namespace {

struct RegisteredApp {
    bool in_use = false;
    char name[kMaxNameLen]{};
    TexeHeader header{};
    TexeEntryFn entry = nullptr;
};

RegisteredApp g_apps[kMaxRegisteredApps]{};
TexeLoadFn g_loader = nullptr;
void* g_loader_ctx = nullptr;
trist::fs::Volume* g_volume = nullptr;

constexpr size_t kMaxLegacyTexeBytes = 32 * 1024;
uint8_t g_texe_load_buf[kMaxLegacyTexeBytes];

char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool str_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower(a[i]) != to_lower(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

void str_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

const char* basename_of(const char* path) {
    if (!path) return "";
    const char* last = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') last = p + 1;
    }
    return last;
}

RegisteredApp* find_app(const char* name_or_path) {
    if (!name_or_path || name_or_path[0] == '\0') return nullptr;
    const char* base = basename_of(name_or_path);
    for (size_t i = 0; i < kMaxRegisteredApps; ++i) {
        if (g_apps[i].in_use && (str_eq_ci(g_apps[i].name, name_or_path) || str_eq_ci(g_apps[i].name, base))) {
            return &g_apps[i];
        }
    }
    return nullptr;
}

bool load_texe_from_fs(const char* path_or_name,
                       const uint8_t** out_bytes,
                       size_t* out_size,
                       void* context) {
    if (!path_or_name || !out_bytes || !out_size || !context) return false;
    auto* vol = static_cast<trist::fs::Volume*>(context);
    if (!vol || !vol->mounted) return false;

    const trist::fs::FileRecord* rec = trist::fs::find_path(vol, path_or_name);
    if (!rec || !rec->in_use || rec->size_bytes == 0 || rec->size_bytes > kMaxLegacyTexeBytes) {
        return false;
    }

    size_t bytes_read = 0;
    if (trist::fs::read_file_bytes(vol, path_or_name, 0, static_cast<size_t>(rec->size_bytes),
                                   g_texe_load_buf, &bytes_read) != trist::fs::Status::Ok ||
        bytes_read != static_cast<size_t>(rec->size_bytes)) {
        return false;
    }

    *out_bytes = g_texe_load_buf;
    *out_size = bytes_read;
    return true;
}

bool resolve_fs_texe_path(trist::fs::Volume* vol, const char* name_or_path, char* out_path, size_t cap) {
    if (!vol || !vol->mounted || !name_or_path) return false;
    if (trist::fs::find_path(vol, name_or_path) != nullptr) {
        str_copy(out_path, cap, name_or_path);
        return true;
    }
    const char* base = basename_of(name_or_path);
    static constexpr const char* kDirs[2] = {"/Programs/", "/TristOS/System504/"};
    for (const char* dir : kDirs) {
        size_t pos = 0;
        for (size_t i = 0; dir[i] != '\0' && pos + 1 < cap; ++i) out_path[pos++] = dir[i];
        for (size_t i = 0; base[i] != '\0' && pos + 1 < cap; ++i) out_path[pos++] = base[i];
        out_path[pos] = '\0';
        if (trist::fs::find_path(vol, out_path) != nullptr) return true;
    }
    return false;
}

} // namespace

void init(TexeLoadFn loader, void* loader_context) {
    g_loader = loader;
    g_loader_ctx = loader_context;
    for (size_t i = 0; i < kMaxRegisteredApps; ++i) {
        g_apps[i].in_use = false;
        g_apps[i].name[0] = '\0';
        g_apps[i].entry = nullptr;
    }
}

void init_with_volume(trist::fs::Volume* vol) {
    g_volume = vol;
    init(load_texe_from_fs, vol);
}

Status register_texe(const char* name_or_path, TexeEntryFn entry, const TexeHeader* header) {
    if (!name_or_path || name_or_path[0] == '\0' || !entry) return Status::InvalidArg;

    RegisteredApp* slot = find_app(name_or_path);
    if (!slot) {
        for (size_t i = 0; i < kMaxRegisteredApps; ++i) {
            if (!g_apps[i].in_use) {
                slot = &g_apps[i];
                break;
            }
        }
    }
    if (!slot) return Status::RegistryFull;

    slot->in_use = true;
    str_copy(slot->name, kMaxNameLen, name_or_path);
    slot->entry = entry;

    if (header) {
        slot->header = *header;
    } else {
        slot->header.magic = kTexeMagic;
        slot->header.version = 1;
        slot->header.flags = 0;
        slot->header.entry_offset = 0;
        slot->header.image_size = 0;
    }
    return Status::Ok;
}

Status unregister_texe(const char* name_or_path) {
    RegisteredApp* slot = find_app(name_or_path);
    if (!slot) return Status::NotFound;
    slot->in_use = false;
    slot->name[0] = '\0';
    slot->entry = nullptr;
    return Status::Ok;
}

InvokeResult invoke_image(const uint8_t* image_bytes, size_t image_size, const InvokeArgs* args) {
    InvokeResult res{};
    if (!image_bytes || image_size < sizeof(TexeHeader)) {
        res.status = Status::InvalidArg;
        return res;
    }
    const auto* hdr = reinterpret_cast<const TexeHeader*>(image_bytes);
    if (hdr->magic != kTexeMagic) {
        res.status = Status::BadMagic;
        return res;
    }
    if (hdr->entry_offset == 0 || hdr->entry_offset >= image_size) {
        res.status = Status::BadEntry;
        return res;
    }
    auto entry = reinterpret_cast<TexeEntryFn>(
        reinterpret_cast<uintptr_t>(image_bytes) + static_cast<uintptr_t>(hdr->entry_offset)
    );
    res.exit_code = entry(args);
    res.handled = true;
    res.status = Status::Ok;
    return res;
}

InvokeResult invoke(const char* name_or_path, const InvokeArgs* args) {
    InvokeResult res{};
    if (!name_or_path || name_or_path[0] == '\0') {
        res.status = Status::InvalidArg;
        return res;
    }

    // 1. Check disk/filesystem Ring 3 .texe or PE32+ .exe executable first
    if (g_volume && g_volume->mounted) {
        char fs_path[trist::fs::kMaxPathLen]{};
        if (resolve_fs_texe_path(g_volume, name_or_path, fs_path, sizeof(fs_path))) {
            trist::pe::PeImageInfo pe_info{};
            if (trist::pe::inspect_file(g_volume, fs_path, &pe_info) == trist::pe::Status::Ok && pe_info.valid) {
                int32_t code = 0;
                const trist::pe::Status pest = trist::pe::execute_pe64(
                    g_volume, fs_path, trist::process_table(), 1, 2, &code);
                if (pest == trist::pe::Status::Ok) {
                    res.exit_code = code;
                    res.handled = true;
                    res.status = Status::Ok;
                    return res;
                }
            }
            trist::texe::ParsedImageInfo info{};
            if (trist::texe::inspect_file(g_volume, fs_path, false, &info) == trist::texe::Status::Ok &&
                info.code_size > 0 &&
                info.code_offset >= sizeof(trist::texe::Header) &&
                trist::texe::has_flag(info.flags, trist::texe::ImageFlags::UserMode)) {
                int32_t code = 0;
                const trist::texe::Status exec_st = trist::texe::execute_in_ring3(
                    g_volume, fs_path, trist::process_table(), 1, 2, &code
                );
                if (exec_st == trist::texe::Status::Ok) {
                    res.exit_code = code;
                    res.handled = true;
                    res.status = Status::Ok;
                    return res;
                }
            }
        }
    }

    // 2. Check registered kernel-hosted .texe applications
    if (RegisteredApp* app = find_app(name_or_path)) {
        if (!app->entry) {
            res.status = Status::BadEntry;
            return res;
        }
        res.exit_code = app->entry(args);
        res.handled = true;
        res.status = Status::Ok;
        return res;
    }

    // 3. Fallback loader callback
    if (g_loader) {
        const uint8_t* bytes = nullptr;
        size_t size = 0;
        if (g_loader(name_or_path, &bytes, &size, g_loader_ctx) && bytes && size > 0) {
            return invoke_image(bytes, size, args);
        }
    }

    res.status = Status::NotFound;
    return res;
}

const char* status_to_string(Status status) {
    switch (status) {
        case Status::Ok:           return "Ok";
        case Status::InvalidArg:   return "InvalidArg";
        case Status::NotFound:     return "NotFound";
        case Status::BadMagic:     return "BadMagic";
        case Status::BadEntry:     return "BadEntry";
        case Status::RegistryFull: return "RegistryFull";
        case Status::Faulted:      return "Faulted";
        default:                   return "Unknown";
    }
}

} // namespace trist::invoker
