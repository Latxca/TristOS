// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstdint>

namespace trist::version {

inline constexpr uint16_t kMajor = 4;
inline constexpr uint16_t kMinor = 1;
inline constexpr uint16_t kPatch = 5;

inline constexpr const char* kVersion = "4.1.5 x64";
inline constexpr const char* kProductName = "TristOS";
inline constexpr const char* kCodename = "Main-Edition";
inline constexpr const char* kArchitecture = "x86_64";
inline constexpr const char* kLicenseShort = "TristOS Proprietary Source-Available License";
inline constexpr const char* kCopyright = "Copyright (c) 2026 Aaron Sumler. All Rights Reserved.";

struct BuildInfo {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    const char* version;
    const char* product_name;
    const char* codename;
    const char* architecture;
    const char* license_short;
    const char* copyright;
};

const BuildInfo& info();
const char* full_string();
const char* license_text();

} // namespace trist::version
