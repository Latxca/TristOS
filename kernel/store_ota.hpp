// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::store_ota {

inline constexpr size_t kMaxStoreItems = 24;
inline constexpr size_t kMaxUrlLen = 192;

enum class ItemKind : uint8_t {
    App = 0,
    Game = 1
};

struct StoreItem {
    bool in_use;
    bool installed;
    bool builtin_fallback;
    ItemKind kind;
    char id[24];
    char title[36];
    char version[16];
    char sha256[65];
    char pkg_path[96];
    char description[64];
    uint32_t size_bytes;
};

struct StoreConfig {
    char server_url[kMaxUrlLen];
    char custom_channel[24];
    bool allow_unsigned;
};

struct OtaManifest {
    bool fetched;
    bool update_available;
    bool staged_ready;
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    char version[24];
    char channel[24];
    char kernel_url[128];
    char kernel_sha256[65];
    uint32_t kernel_size;
    char efi_url[128];
    char efi_sha256[65];
    uint32_t efi_size;
    char notes[96];
};

void init();

// Store configuration, catalog sync & package install/uninstall
const StoreConfig& store_config();
void set_store_server_url(const char* url);
bool sync_store_catalog();
size_t store_item_count();
const StoreItem* store_item(size_t index);
bool install_store_item(const char* id);
bool remove_store_item(const char* id);
void run_store_app();

// Over-the-Air (OTA) update configuration, check, stage & apply
const char* ota_server_url();
const char* ota_channel();
void set_ota_server_url(const char* url);
void set_ota_channel(const char* channel);
const OtaManifest& ota_status();
bool check_ota_updates();
bool download_and_stage_ota();
bool apply_staged_ota_and_reboot(bool auto_reboot);
void run_ota_app();

// Background _updated.texe cooperative daemon tick
void updated_service_tick(uint64_t now_ms);

} // namespace trist::store_ota
