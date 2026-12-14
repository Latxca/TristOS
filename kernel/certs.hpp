// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "codecs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::certs {

enum class Kind : uint8_t { RootAuthority, IntermediateAuthority, SystemSigning };

struct Certificate {
    const char* name;
    const char* pem;
    Kind kind;
    bool builtin;
    bool revoked;
};

struct Store {
    const Certificate* certificates;
    size_t count;
};

void initialize(Store* store);
const Certificate* find(const Store* store, const char* name);
bool is_trusted(const Store* store, const char* pem);
bool is_system_signing_certificate(const Store* store, const char* pem);
bool decode_pem_to_der(const char* pem, uint8_t* out_der, size_t capacity, size_t* out_len);
bool inspect_pem(const char* pem, TristX509Info* out_info, uint8_t out_sha256[32]);
void show(const Store* store);
void certmgr_ui(const Store* store);

} // namespace trist::certs
