// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "api.hpp"
#include "clock.hpp"
#include "settings.hpp"
#include "users.hpp"

namespace trist::api {

namespace {

void copy_text(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (src[i] != '\0' && i + 1 < cap) {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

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

int32_t handle_get_user_age(uint64_t arg0, uint64_t) {
    if (arg0 == 0) {
        return static_cast<int32_t>(Status::InvalidArg);
    }
    auto* out = reinterpret_cast<UserAgeInfo*>(arg0);
    *out = UserAgeInfo{};

    const users::User* u = users::active_user();
    if (u == nullptr || !u->enabled) {
        return static_cast<int32_t>(Status::NotAuthenticated);
    }

    const auto& cfg = get_settings();
    copy_text(out->username, sizeof(out->username), u->name);
    copy_text(out->country, sizeof(out->country), u->country[0] ? u->country : "Unspecified");
    copy_text(out->state_region, sizeof(out->state_region), u->state_region[0] ? u->state_region : "Unspecified");
    out->age = cfg.regional_age_api_enabled ? u->age : 0;
    out->age_provided = cfg.regional_age_api_enabled ? u->age_provided : 0;
    out->age_signal_required = u->age_signal_required;
    out->age_bracket = cfg.regional_age_api_enabled ? u->age_bracket : static_cast<uint8_t>(users::AgeBracket::Unknown);
    out->is_adult = cfg.regional_age_api_enabled ? u->is_adult : 0;
    out->coppa_restricted = (u->coppa_under_13 != 0 && cfg.coppa_parental_gate) ? 1 : 0;
    out->ca_ab1043_applies = users::is_california_region(u->country, u->state_region) ? 1 : 0;
    out->uk_osa_applies = users::is_united_kingdom_region(u->country, u->state_region) ? 1 : 0;
    out->telemetry_allowed = (cfg.telemetry_enabled && !out->coppa_restricted) ? 1 : 0;
    out->federal_compliant = u->federal_compliance_ack;
    out->reserved = 0;

    if (out->age_signal_required && !out->age_provided) {
        return static_cast<int32_t>(Status::AgeRequired);
    }
    return static_cast<int32_t>(Status::Ok);
}

int32_t handle_get_compliance_status(uint64_t arg0, uint64_t) {
    if (arg0 == 0) {
        return static_cast<int32_t>(Status::InvalidArg);
    }
    auto* out = reinterpret_cast<FederalComplianceStatus*>(arg0);
    *out = FederalComplianceStatus{};

    const auto& cfg = get_settings();
    const users::User* u = users::active_user();
    out->coppa_enforced = cfg.coppa_parental_gate ? 1 : 0;
    out->accessibility_508 = 1;
    out->telemetry_minimized = (!cfg.telemetry_enabled || (u != nullptr && u->coppa_under_13 != 0)) ? 1 : 0;
    out->encryption_ear_notice = 1;
    out->fcc_part15_notice = 1;
    out->region_configured = (u != nullptr && u->country[0] != '\0') ? 1 : 0;
    out->age_signal_ready = (u != nullptr && (!u->age_signal_required || u->age_provided != 0)) ? 1 : 0;
    out->compliant = (out->coppa_enforced && out->accessibility_508 && out->encryption_ear_notice &&
                      out->fcc_part15_notice && (u == nullptr || out->age_signal_ready))
                         ? 1
                         : 0;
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
        case ApiCall::GetUserAgeSignal:
            return handle_get_user_age(arg0, arg1);
        case ApiCall::GetComplianceStatus:
            return handle_get_compliance_status(arg0, arg1);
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

Status get_user_age_info(UserAgeInfo& out) {
    return static_cast<Status>(
        invoke(ApiCall::GetUserAgeSignal, reinterpret_cast<uint64_t>(&out), 0)
    );
}

Status get_compliance_status(FederalComplianceStatus& out) {
    return static_cast<Status>(
        invoke(ApiCall::GetComplianceStatus, reinterpret_cast<uint64_t>(&out), 0)
    );
}

} // namespace trist::api
