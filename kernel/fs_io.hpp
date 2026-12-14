// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstddef>
#include <cstdint>

namespace trist::fs { struct Volume; }

namespace trist::fsio {

inline constexpr size_t BLOCK_SIZE = 512;
inline constexpr size_t MAX_OPEN_FILES = 32;
inline constexpr size_t MAX_PATH_LEN = 128;

enum class IoStatus : int32_t {
    Ok = 0,
    InvalidArg = -1,
    NotFound = -2,
    NoSpace = -3,
    TooManyOpen = -4,
    BadHandle = -5,
    IoError = -6,
    EndOfFile = -7,
};

enum OpenFlags : uint32_t {
    OpenRead   = 1u << 0,
    OpenWrite  = 1u << 1,
    OpenCreate = 1u << 2,
    OpenAppend = 1u << 3,
    OpenTrunc  = 1u << 4,
};

enum class SeekOrigin : uint8_t {
    Begin = 0,
    Current = 1,
    End = 2,
};

using FileHandle = int32_t;
inline constexpr FileHandle INVALID_HANDLE = -1;

struct FileInfo {
    uint64_t size_bytes = 0;
    uint32_t start_block = 0;
    uint32_t block_count = 0;
    bool is_directory = false;
};

struct BlockDeviceOps {
    void* ctx = nullptr;
    bool (*read_blocks)(void* ctx, uint64_t lba, uint32_t count, void* out_buf) = nullptr;
    bool (*write_blocks)(void* ctx, uint64_t lba, uint32_t count, const void* in_buf) = nullptr;
};

void init(const BlockDeviceOps& device);
void bind_volume(trist::fs::Volume* vol);

IoStatus open(const char* path, uint32_t flags, FileHandle& out_handle);
IoStatus close(FileHandle handle);
IoStatus read(FileHandle handle, void* dst, size_t bytes_to_read, size_t& out_bytes_read);
IoStatus write(FileHandle handle, const void* src, size_t bytes_to_write, size_t& out_bytes_written);
IoStatus seek(FileHandle handle, int64_t offset, SeekOrigin origin, uint64_t& out_new_pos);
IoStatus stat(const char* path, FileInfo& out_info);

// Direct block-level helpers for filesystem metadata / sector access
IoStatus read_block(uint64_t lba, uint8_t out_block[BLOCK_SIZE]);
IoStatus write_block(uint64_t lba, const uint8_t in_block[BLOCK_SIZE]);

} // namespace trist::fsio
