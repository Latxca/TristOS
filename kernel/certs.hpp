// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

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
void show(const Store* store);

}
