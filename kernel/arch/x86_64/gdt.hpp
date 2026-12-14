// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "task_switch.hpp"
#include <stdint.h>

namespace trist::arch::x86_64 {

void init_gdt_and_tss(uint64_t initial_rsp0);
void update_tss_descriptor(const TaskStateSegment* tss_ptr);

} // namespace trist::arch::x86_64
