// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// Freestanding User-Mode (Ring 3) .texe SDK for TristOS 4.1+

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist_sdk {

struct ScreenInfo {
    uint32_t width;
    uint32_t height;
    uint32_t graphics_mode;
    uint32_t reserved;
};

struct MouseState {
    int32_t x;
    int32_t y;
    int32_t buttons;
    int32_t ps2_present;
};

inline int64_t syscall3(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    int64_t ret = 0;
    asm volatile("int $0x80"
                 : "=a"(ret)
                 : "a"(nr), "D"(a0), "S"(a1), "d"(a2)
                 : "rcx", "r11", "memory");
    return ret;
}

// Fast hardware SYSCALL/SYSRET entry (IA32_LSTAR)
inline int64_t syscall3_fast(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2) {
    int64_t ret = 0;
    asm volatile("syscall"
                 : "=a"(ret)
                 : "a"(nr), "D"(a0), "S"(a1), "d"(a2)
                 : "rcx", "r11", "memory");
    return ret;
}

inline int64_t write_console(const char* buf, size_t len) { return syscall3(1, reinterpret_cast<uint64_t>(buf), len, 0); }
[[noreturn]] inline void exit(int32_t code) { (void)syscall3(2, static_cast<uint64_t>(code), 0, 0); for (;;) {} }
inline uint64_t uptime_ms() { return static_cast<uint64_t>(syscall3(4, 0, 0, 0)); }
inline int32_t open_file(const char* path, uint32_t flags) { return static_cast<int32_t>(syscall3(5, reinterpret_cast<uint64_t>(path), flags, 0)); }
inline int64_t read_file(int32_t fd, void* dst, size_t len) { return syscall3(6, static_cast<uint64_t>(fd), reinterpret_cast<uint64_t>(dst), len); }
inline int32_t close_file(int32_t fd) { return static_cast<int32_t>(syscall3(7, static_cast<uint64_t>(fd), 0, 0)); }
inline int64_t write_file(int32_t fd, const void* src, size_t len) { return syscall3(8, static_cast<uint64_t>(fd), reinterpret_cast<uint64_t>(src), len); }
inline void yield() { (void)syscall3(9, 0, 0, 0); }
inline char poll_key() { return static_cast<char>(syscall3(10, 0, 0, 0) & 0xFF); }
inline void sleep_ms(uint64_t ms) { (void)syscall3(11, ms, 0, 0); }
inline void clear_screen(uint8_t attr = 0x07) { (void)syscall3(12, attr, 0, 0); }

inline int32_t draw_rect(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgb) {
    const uint64_t xy = (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y);
    const uint64_t wh = (static_cast<uint64_t>(static_cast<uint32_t>(w)) << 32) | static_cast<uint32_t>(h);
    return static_cast<int32_t>(syscall3(13, xy, wh, rgb));
}

inline int32_t draw_text(int32_t x, int32_t y, const char* text, uint32_t fg_rgb) {
    const uint64_t xy = (static_cast<uint64_t>(static_cast<uint32_t>(x)) << 32) | static_cast<uint32_t>(y);
    return static_cast<int32_t>(syscall3(14, xy, reinterpret_cast<uint64_t>(text), fg_rgb));
}

inline int32_t play_tone(uint16_t freq_hz, uint16_t ms) { return static_cast<int32_t>(syscall3(15, freq_hz, ms, 0)); }
inline uint64_t random_u64() { return static_cast<uint64_t>(syscall3(16, 0, 0, 0)); }
inline int32_t get_screen_info(ScreenInfo* out) { return static_cast<int32_t>(syscall3(17, reinterpret_cast<uint64_t>(out), 0, 0)); }
inline int32_t get_mouse(MouseState* out) { return static_cast<int32_t>(syscall3(18, reinterpret_cast<uint64_t>(out), 0, 0)); }
// Returns 0 = BFU (Before First Unlock, keys purged), 1 = AFU (After First Unlock, keys in RAM)
inline int32_t security_mode() { return static_cast<int32_t>(syscall3(19, 0, 0, 0)); }
inline bool is_afu_unlocked() { return security_mode() == 1; }
inline uint32_t getpid() { return static_cast<uint32_t>(syscall3(20, 0, 0, 0)); }
inline uint64_t alloc_pages(uint64_t hint_va, uint64_t pages) { return static_cast<uint64_t>(syscall3(21, hint_va, pages, 0)); }
inline int32_t sched_stats(uint64_t out4[4]) { return static_cast<int32_t>(syscall3(22, reinterpret_cast<uint64_t>(out4), 0, 0)); }

// Federal Law & Regional Age Assurance API (CA AB 1043 / UK OSA / US COPPA)
enum AgeBracket : uint8_t {
    kAgeUnknown     = 0,
    kAgeUnder13     = 1,
    kAge13To15      = 2,
    kAge16To17      = 3,
    kAgeAdult18Plus = 4
};

struct UserAgeInfo {
    char username[24];
    char country[32];
    char state_region[32];
    uint16_t age;
    uint8_t age_provided;
    uint8_t age_signal_required;
    uint8_t age_bracket;
    uint8_t is_adult;
    uint8_t coppa_restricted;
    uint8_t ca_ab1043_applies;
    uint8_t uk_osa_applies;
    uint8_t telemetry_allowed;
    uint8_t federal_compliant;
    uint8_t reserved;
};

struct FederalComplianceStatus {
    uint8_t compliant;
    uint8_t coppa_enforced;
    uint8_t accessibility_508;
    uint8_t telemetry_minimized;
    uint8_t encryption_ear_notice;
    uint8_t fcc_part15_notice;
    uint8_t region_configured;
    uint8_t age_signal_ready;
};

inline int32_t get_user_age(UserAgeInfo* out) { return static_cast<int32_t>(syscall3(23, reinterpret_cast<uint64_t>(out), 0, 0)); }
inline int32_t get_compliance_status(FederalComplianceStatus* out) { return static_cast<int32_t>(syscall3(24, reinterpret_cast<uint64_t>(out), 0, 0)); }
inline int32_t spawn_texe(const char* path) { return static_cast<int32_t>(syscall3(25, reinterpret_cast<uint64_t>(path), 0, 0)); }
inline int32_t kill_pid(uint32_t pid) { return static_cast<int32_t>(syscall3(26, pid, 0, 0)); }
inline const char* age_bracket_name(uint8_t bracket) {
    switch (bracket) {
        case kAgeUnder13: return "Under 13";
        case kAge13To15: return "13-15";
        case kAge16To17: return "16-17";
        case kAgeAdult18Plus: return "18+";
        default: return "Unknown";
    }
}

} // namespace trist_sdk
