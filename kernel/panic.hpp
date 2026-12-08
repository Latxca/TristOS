// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstdint>

namespace trist::panic {

enum class Severity : uint8_t {
    Stupidity = 0,          // Recoverable / invalid input / app or logic error -> Yellow Screen
    AngelOfComputerDeath = 1 // Fatal hardware/kernel/thermal/overclock fault -> Red Screen
};

struct FaultContext {
    const char* code = "UNKNOWN_FAULT";
    const char* message = "Unspecified error";
    const char* subsystem = "KERNEL";
    uint64_t rip = 0;
    uint64_t rsp = 0;
    uint64_t error_code = 0;
    bool hardware_fried = false;
};

// Trigger a Yellow Screen of Stupidity (can halt or return if recoverable)
void yellow_screen_of_stupidity(
    const char* code,
    const char* message,
    const char* subsystem = "RUNTIME",
    bool allow_continue = true
);

// Trigger the Red Screen of the Angel of Computer Death (always disables interrupts and halts)
[[noreturn]] void red_screen_of_death(
    const char* code,
    const char* message,
    const char* subsystem = "HARDWARE",
    bool hardware_fried = true,
    uint64_t rip = 0,
    uint64_t rsp = 0,
    uint64_t error_code = 0
);

// Unified entry point if severity is chosen dynamically
void trigger(Severity severity, const FaultContext& ctx, bool allow_continue = false);

// Helper check for CPU/thermal/MSR anomalies (e.g., thermal trip or machine check)
void check_hardware_health();

} // namespace trist::panic
