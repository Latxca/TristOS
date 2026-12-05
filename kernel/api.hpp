#pragma once

#include <cstdint>

namespace tristos::api {

struct DateTime {
    uint16_t year;
    uint8_t month;   // 1 - 12
    uint8_t day;     // 1 - 31
    uint8_t hour;    // 0 - 23
    uint8_t minute;  // 0 - 59
    uint8_t second;  // 0 - 59
};

enum class ApiCall : uint32_t {
    GetDateTime = 1,
    GetUptimeMs = 2,
};

enum class Status : int32_t {
    Ok = 0,
    InvalidArg = -1,
    Unsupported = -2,
};

using ApiHandlerFn = int32_t (*)(uint64_t arg0, uint64_t arg1);

} // namespace tristos::api
