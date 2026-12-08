// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "invoker.hpp"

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

bool str_eq(const char* a, const char* b) {
    if (!a || !b) {
        return false;
    }
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

void str_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) {
        return;
    }
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

RegisteredApp* find_app(const char* name_or_path) {
    if (!name_or_path || name_or_path[0] == '\0') {
        return nullptr;
    }
    for (size_t i = 0; i < kMaxRegisteredApps; ++i) {
        if (g_apps[i].in_use && str_eq(g_apps[i].name, name_or_path)) {
            return &g_apps[i];
        }
    }
    return nullptr;
}

bool validate_header(const TexeHeader& hdr, size_t actual_size) {
    if (hdr.magic != kTexeMagic) {
        return false;
    }
    if (hdr.image_size > 0 && hdr.image_size > actual_size) {
        return false;
    }
    if (hdr.entry_offset > 0 && hdr.entry_offset >= actual_size) {
        return false;
    }
    return true;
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

Status register_texe(const char* name_or_path, TexeEntryFn entry, const TexeHeader* header) {
    if (!name_or_path || name_or_path[0] == '\0' || !entry) {
        return Status::InvalidArg;
    }

    RegisteredApp* slot = find_app(name_or_path);
    if (!slot) {
        for (size_t i = 0; i < kMaxRegisteredApps; ++i) {
            if (!g_apps[i].in_use) {
                slot = &g_apps[i];
                break;
            }
        }
    }
    if (!slot) {
        return Status::RegistryFull;
    }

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
    if (!slot) {
        return Status::NotFound;
    }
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
    if (!validate_header(*hdr, image_size)) {
        res.status = Status::BadMagic;
        return res;
    }

    // In a freestanding kernel, jumping directly into arbitrary unmapped disk bytes can
    // fault unless mapped with execute permissions; if entry_offset is 0, treat payload
    // after header as metadata/resource rather than raw machine code.
    if (hdr->entry_offset == 0) {
        res.status = Status::BadEntry;
        return res;
    }

    auto entry = reinterpret_cast<TexeEntryFn>(
        reinterpret_cast<uintptr_t>(image_bytes) + static_cast<uintptr_t>(hdr->entry_offset)
    );
    if (!entry) {
        res.status = Status::BadEntry;
        return res;
    }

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

    // 1. Check registered .texe entry points first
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

    // 2. Otherwise query the loader callback (e.g., reading from trist::fs)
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
