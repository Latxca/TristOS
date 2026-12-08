// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "api.hpp"
#include "clock.hpp"

namespace trist::api {

namespace {

int32_t handle_get_datetime(uint64_t arg0, uint64_t) {
    if (arg0 == 0) {
        return static_cast<int32_t>(Status::InvalidArg);
    }

    auto* out = reinterpret_cast<DateTime*>(arg0);

    // Replace these reads with your real RTC / system clock getters in kernel/clock.hpp
    // and ensure `out` is mapped/writable for the calling app.
    const auto now = trist::clock::now();
    out->year = now.year;
    out->month = now.month;
    out->day = now.day;
    out->hour = now.hour;
    out->minute = now.minute;
    out->second = now.second;

    return static_cast<int32_t>(Status::Ok);
}

int32_t handle_get_uptime_ms(uint64_t arg0, uint64_t) {
    if (arg0 == 0) {
        return static_cast<int32_t>(Status::InvalidArg);
    }

    auto* out_ms = reinterpret_cast<uint64_t*>(arg0);
    *out_ms = trist::clock::uptime_ms();
    return static_cast<int32_t>(Status::Ok);
}

} // namespace

void init() {
    // Hook for future API table / privilege setup
}

int32_t invoke(ApiCall call, uint64_t arg0, uint64_t arg1) {
    switch (call) {
        case ApiCall::GetDateTime:
            return handle_get_datetime(arg0, arg1);
        case ApiCall::GetUptimeMs:
            return handle_get_uptime_ms(arg0, arg1);
        default:
            return static_cast<int32_t>(Status::Unsupported);
    }
}

Status get_datetime(DateTime& out) {
    return static_cast<Status>(
        invoke(ApiCall::GetDateTime, reinterpret_cast<uint64_t>(&out), 0)
    );
}

Status get_uptime_ms(uint64_t& out_ms) {
    return static_cast<Status>(
        invoke(ApiCall::GetUptimeMs, reinterpret_cast<uint64_t>(&out_ms), 0)
    );
}

} // namespace trist::api
