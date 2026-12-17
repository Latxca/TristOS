// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::security {

enum class Mode : uint8_t {
    BFU = 0, // Before First Unlock: filesystem encryption keys PURGED from RAM
    AFU = 1, // After First Unlock: filesystem master key loaded in RAM for apps
};

inline constexpr uint32_t kKeybagMagic = 0x54524B42u; // "TRKB"
inline constexpr uint32_t kKeybagIterations = 4096u;

// Reset security state to BFU after boot/restart and bind volume keybag presence.
void init_bfu(trist::fs::Volume* vol);

// Immediately purge FMEK and derived buffers from RAM using compiler-barrier zeroing.
void purge_keys_to_bfu();

// Queries
Mode mode();
const char* mode_name();
bool is_bfu();
bool is_afu();
bool is_screen_locked();
bool has_keybag();
bool key_present_in_ram();
uint64_t unlock_count();
uint64_t purge_count();

// Provision a new 256-bit FMEK sealed under password into /TristOS/Config/keybag.dat and enter AFU.
bool provision_keybag(trist::fs::Volume* vol, const char* password);

// First Unlock (BFU -> AFU): derive KEK, authenticate & unwrap FMEK into RAM.
bool unlock_first(trist::fs::Volume* vol, const char* password);

// Re-wrap active FMEK under a new password while in AFU mode.
bool rekey_password(trist::fs::Volume* vol, const char* old_password, const char* new_password);

// Interactive AFU lock flag (keys remain resident in RAM so apps keep running).
void set_screen_locked(bool locked);

// Kernel-internal key accessor used by trist::fs (returns false when in BFU).
bool copy_fmek_if_afu(uint8_t out_key[32]);

// Encrypt any unencrypted user/app data files in /Users and /ProgramData while in AFU.
uint32_t encrypt_user_tree(trist::fs::Volume* vol);

// Render detailed BFU/AFU and RAM key state telemetry.
void show_status(trist::fs::Volume* vol);

} // namespace trist::security
