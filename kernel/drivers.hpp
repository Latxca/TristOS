// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stdint.h>

namespace trist::drivers {

struct Driver { const char* name; bool present; bool generic; };
struct DriverTable { Driver entries[10]; uint32_t count; };

void initialize(DriverTable* table);
void show(const DriverTable* table);

}
