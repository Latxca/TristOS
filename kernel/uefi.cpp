// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "uefi.hpp"

namespace trist::uefi {

SecureBootStatus query_secure_boot(SystemTable* system_table) {
    SecureBootStatus status{};
    if (!system_table || !system_table->runtime_services || !system_table->runtime_services->get_variable) {
        return status;
    }

    status.queried = true;

    uint8_t sb_val = 0;
    size_t sb_size = sizeof(sb_val);
    EfiStatus st = system_table->runtime_services->get_variable(
        u"SecureBoot", &kEfiGlobalVariableGuid, nullptr, &sb_size, &sb_val
    );
    if (st == kEfiSuccess && sb_size >= 1) {
        status.secure_boot_enabled = (sb_val != 0);
    }

    uint8_t sm_val = 0;
    size_t sm_size = sizeof(sm_val);
    st = system_table->runtime_services->get_variable(
        u"SetupMode", &kEfiGlobalVariableGuid, nullptr, &sm_size, &sm_val
    );
    if (st == kEfiSuccess && sm_size >= 1) {
        status.setup_mode = (sm_val != 0);
    }

    return status;
}

bool verify_fs_image_signature(const uint8_t* image_bytes, size_t image_size, void* user_ctx) {
    if (image_bytes == nullptr || image_size == 0 || user_ctx == nullptr) {
        return false;
    }

    const auto* ctx = static_cast<const FsSignatureVerifyContext*>(user_ctx);
    if (ctx->volume == nullptr || !ctx->volume->mounted || ctx->file_path == nullptr || ctx->file_path[0] == '\0') {
        return false;
    }

    const fs::FileRecord* rec = fs::find_path(ctx->volume, ctx->file_path);
    if (rec == nullptr || !rec->in_use) {
        return false;
    }

    return fs::verify_signature(ctx->volume, rec);
}

bool enforce_image_policy(const SecureBootStatus& sb,
                          const uint8_t* image_bytes,
                          size_t image_size,
                          ImageVerifyFn verify_fn,
                          void* user_ctx,
                          bool allow_unsigned_when_sb_off) {
    if (!image_bytes || image_size == 0) {
        return false;
    }

    if (verify_fn != nullptr) {
        const bool ok = verify_fn(image_bytes, image_size, user_ctx);
        if (ok) {
            return true;
        }
        // If verification fails while Secure Boot is enabled, always block execution.
        if (sb.secure_boot_enabled) {
            return false;
        }
        return allow_unsigned_when_sb_off;
    }

    // No verifier provided: block when Secure Boot is active, allow only if explicitly permitted.
    if (sb.secure_boot_enabled) {
        return false;
    }
    return allow_unsigned_when_sb_off;
}

} // namespace trist::uefi
