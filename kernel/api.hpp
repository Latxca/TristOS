// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <cstdint>

namespace trist::api {

struct DateTime {
    uint16_t year;
    uint8_t month;
    uint8_t day;
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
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

void init();
int32_t invoke(ApiCall call, uint64_t arg0 = 0, uint64_t arg1 = 0);
Status get_datetime(DateTime& out);
Status get_uptime_ms(uint64_t& out_ms);

}
