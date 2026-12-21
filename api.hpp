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

enum class ApiCall : uint32_t {
    GetDateTime = 1,
    GetUptimeMs = 2,
    GetUserAgeSignal = 3,
    GetComplianceStatus = 4,
};

enum class Status : int32_t {
    Ok = 0,
    InvalidArg = -1,
    Unsupported = -2,
    NotAuthenticated = -3,
    AgeRequired = -4,
};

using ApiHandlerFn = int32_t (*)(uint64_t arg0, uint64_t arg1);

void init();
int32_t invoke(ApiCall call, uint64_t arg0 = 0, uint64_t arg1 = 0);
Status get_datetime(DateTime& out);
Status get_uptime_ms(uint64_t& out_ms);
Status get_user_age_info(UserAgeInfo& out);
Status get_compliance_status(FederalComplianceStatus& out);

}
