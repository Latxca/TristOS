// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "fs_io.hpp"

namespace trist::fsio {

namespace {

struct OpenFileSlot {
    bool in_use = false;
    uint32_t flags = 0;
    uint64_t position = 0;
    uint64_t file_size = 0;
    uint64_t base_lba = 0;
    uint32_t max_blocks = 0;
};

BlockDeviceOps g_dev{};
bool g_initialized = false;
OpenFileSlot g_table[MAX_OPEN_FILES]{};

size_t cstr_len(const char* s) {
    if (!s) {
        return 0;
    }
    size_t n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

void mem_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

void mem_zero(void* dst, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        d[i] = 0;
    }
}

// Deterministic fallback slot mapping until connected directly to your fs/inode table
uint64_t path_to_base_lba(const char* path) {
    uint64_t hash = 14695981039346656037ULL;
    for (size_t i = 0; path[i] != '\0'; ++i) {
        hash ^= static_cast<uint8_t>(path[i]);
        hash *= 1099511628211ULL;
    }
    // Reserve LBAs 0..255 for boot/kernel/metadata; place data regions above LBA 256
    return 256ULL + ((hash % 4096ULL) * 64ULL);
}

OpenFileSlot* get_slot(FileHandle handle) {
    if (handle < 0 || static_cast<size_t>(handle) >= MAX_OPEN_FILES) {
        return nullptr;
    }
    OpenFileSlot& slot = g_table[handle];
    return slot.in_use ? &slot : nullptr;
}

} // namespace

void init(const BlockDeviceOps& device) {
    g_dev = device;
    g_initialized = (g_dev.read_blocks != nullptr && g_dev.write_blocks != nullptr);
    for (size_t i = 0; i < MAX_OPEN_FILES; ++i) {
        g_table[i].in_use = false;
    }
}

IoStatus read_block(uint64_t lba, uint8_t out_block[BLOCK_SIZE]) {
    if (!g_initialized || !out_block) {
        return IoStatus::InvalidArg;
    }
    if (!g_dev.read_blocks(g_dev.ctx, lba, 1, out_block)) {
        return IoStatus::IoError;
    }
    return IoStatus::Ok;
}

IoStatus write_block(uint64_t lba, const uint8_t in_block[BLOCK_SIZE]) {
    if (!g_initialized || !in_block) {
        return IoStatus::InvalidArg;
    }
    if (!g_dev.write_blocks(g_dev.ctx, lba, 1, in_block)) {
        return IoStatus::IoError;
    }
    return IoStatus::Ok;
}

IoStatus open(const char* path, uint32_t flags, FileHandle& out_handle) {
    out_handle = INVALID_HANDLE;
    if (!g_initialized || !path || path[0] == '\0' || cstr_len(path) >= MAX_PATH_LEN) {
        return IoStatus::InvalidArg;
    }
    if ((flags & (OpenRead | OpenWrite)) == 0) {
        return IoStatus::InvalidArg;
    }

    size_t free_idx = MAX_OPEN_FILES;
    for (size_t i = 0; i < MAX_OPEN_FILES; ++i) {
        if (!g_table[i].in_use) {
            free_idx = i;
            break;
        }
    }
    if (free_idx == MAX_OPEN_FILES) {
        return IoStatus::TooManyOpen;
    }

    OpenFileSlot& slot = g_table[free_idx];
    mem_zero(&slot, sizeof(slot));
    slot.in_use = true;
    slot.flags = flags;
    slot.base_lba = path_to_base_lba(path);
    slot.max_blocks = 64;
    slot.file_size = (flags & OpenTrunc) ? 0 : (static_cast<uint64_t>(slot.max_blocks) * BLOCK_SIZE);
    slot.position = (flags & OpenAppend) ? slot.file_size : 0;

    out_handle = static_cast<FileHandle>(free_idx);
    return IoStatus::Ok;
}

IoStatus close(FileHandle handle) {
    OpenFileSlot* slot = get_slot(handle);
    if (!slot) {
        return IoStatus::BadHandle;
    }
    slot->in_use = false;
    return IoStatus::Ok;
}

IoStatus read(FileHandle handle, void* dst, size_t bytes_to_read, size_t& out_bytes_read) {
    out_bytes_read = 0;
    OpenFileSlot* slot = get_slot(handle);
    if (!slot || !dst) {
        return IoStatus::BadHandle;
    }
    if ((slot->flags & OpenRead) == 0) {
        return IoStatus::InvalidArg;
    }
    if (bytes_to_read == 0) {
        return IoStatus::Ok;
    }
    if (slot->position >= slot->file_size) {
        return IoStatus::EndOfFile;
    }

    const uint64_t remaining_in_file = slot->file_size - slot->position;
    size_t to_read = bytes_to_read;
    if (static_cast<uint64_t>(to_read) > remaining_in_file) {
        to_read = static_cast<size_t>(remaining_in_file);
    }

    auto* out = static_cast<uint8_t*>(dst);
    size_t copied = 0;
    uint8_t sector[BLOCK_SIZE];

    while (copied < to_read) {
        const uint64_t block_index = slot->position / BLOCK_SIZE;
        const size_t block_offset = static_cast<size_t>(slot->position % BLOCK_SIZE);
        const size_t chunk = BLOCK_SIZE - block_offset;
        const size_t step = (to_read - copied < chunk) ? (to_read - copied) : chunk;

        IoStatus st = read_block(slot->base_lba + block_index, sector);
        if (st != IoStatus::Ok) {
            out_bytes_read = copied;
            return st;
        }

        mem_copy(out + copied, sector + block_offset, step);
        slot->position += step;
        copied += step;
    }

    out_bytes_read = copied;
    return IoStatus::Ok;
}

IoStatus write(FileHandle handle, const void* src, size_t bytes_to_write, size_t& out_bytes_written) {
    out_bytes_written = 0;
    OpenFileSlot* slot = get_slot(handle);
    if (!slot || !src) {
        return IoStatus::BadHandle;
    }
    if ((slot->flags & OpenWrite) == 0) {
        return IoStatus::InvalidArg;
    }
    if (bytes_to_write == 0) {
        return IoStatus::Ok;
    }

    const uint64_t capacity_bytes = static_cast<uint64_t>(slot->max_blocks) * BLOCK_SIZE;
    if (slot->position >= capacity_bytes) {
        return IoStatus::NoSpace;
    }

    const uint64_t avail_space = capacity_bytes - slot->position;
    size_t to_write = bytes_to_write;
    IoStatus tail_status = IoStatus::Ok;
    if (static_cast<uint64_t>(to_write) > avail_space) {
        to_write = static_cast<size_t>(avail_space);
        tail_status = IoStatus::NoSpace;
    }

    const auto* in = static_cast<const uint8_t*>(src);
    size_t written = 0;
    uint8_t sector[BLOCK_SIZE];

    while (written < to_write) {
        const uint64_t block_index = slot->position / BLOCK_SIZE;
        const size_t block_offset = static_cast<size_t>(slot->position % BLOCK_SIZE);
        const size_t chunk = BLOCK_SIZE - block_offset;
        const size_t step = (to_write - written < chunk) ? (to_write - written) : chunk;

        if (step < BLOCK_SIZE) {
            IoStatus r_st = read_block(slot->base_lba + block_index, sector);
            if (r_st != IoStatus::Ok) {
                out_bytes_written = written;
                return r_st;
            }
        }

        mem_copy(sector + block_offset, in + written, step);

        IoStatus w_st = write_block(slot->base_lba + block_index, sector);
        if (w_st != IoStatus::Ok) {
            out_bytes_written = written;
            return w_st;
        }

        slot->position += step;
        if (slot->position > slot->file_size) {
            slot->file_size = slot->position;
        }
        written += step;
    }

    out_bytes_written = written;
    return tail_status;
}

IoStatus seek(FileHandle handle, int64_t offset, SeekOrigin origin, uint64_t& out_new_pos) {
    OpenFileSlot* slot = get_slot(handle);
    if (!slot) {
        return IoStatus::BadHandle;
    }

    int64_t base = 0;
    switch (origin) {
        case SeekOrigin::Begin:
            base = 0;
            break;
        case SeekOrigin::Current:
            base = static_cast<int64_t>(slot->position);
            break;
        case SeekOrigin::End:
            base = static_cast<int64_t>(slot->file_size);
            break;
        default:
            return IoStatus::InvalidArg;
    }

    int64_t target = base + offset;
    if (target < 0) {
        return IoStatus::InvalidArg;
    }

    slot->position = static_cast<uint64_t>(target);
    out_new_pos = slot->position;
    return IoStatus::Ok;
}

IoStatus stat(const char* path, FileInfo& out_info) {
    if (!g_initialized || !path || path[0] == '\0') {
        return IoStatus::InvalidArg;
    }
    mem_zero(&out_info, sizeof(out_info));
    out_info.start_block = static_cast<uint32_t>(path_to_base_lba(path));
    out_info.block_count = 64;
    out_info.size_bytes = static_cast<uint64_t>(out_info.block_count) * BLOCK_SIZE;
    out_info.is_directory = false;
    return IoStatus::Ok;
}

} // namespace trist::fsio
