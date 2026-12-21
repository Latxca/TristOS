// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include "fs.hpp"
#include <stddef.h>
#include <stdint.h>

namespace trist::users {

constexpr uint32_t kUserDbVersionV1 = 1;
constexpr uint32_t kUserDbVersion = 2;
constexpr uint32_t kMaxUsers = 8;
constexpr uint32_t kGroupUsers = 1;
constexpr uint32_t kGroupAdmins = 2;
constexpr uint32_t kPermissionRead = 1;
constexpr uint32_t kPermissionWrite = 2;
constexpr uint32_t kPermissionExecute = 4;
constexpr uint32_t kPermissionManageUsers = 8;

enum class AgeBracket : uint8_t {
    Unknown     = 0, // Age not requested / not provided
    Under13     = 1, // < 13  (COPPA & CA AB 1043 tier 1)
    Age13To15   = 2, // 13-15 (CA AB 1043 tier 2 / UK teen)
    Age16To17   = 3, // 16-17 (CA AB 1043 tier 3 / UK 16+)
    Adult18Plus = 4  // 18+   (Adult)
};

struct User {
    char name[24];
    char display_name[32];
    uint32_t groups;
    uint32_t permissions;
    uint64_t password_hash[4];
    uint8_t hidden;
    uint8_t enabled;
    // Federal Law & Regional Age Assurance fields (UserDB v2)
    uint16_t age;
    uint8_t age_provided;
    uint8_t age_signal_required;
    uint8_t age_bracket;
    uint8_t is_adult;
    uint8_t coppa_under_13;
    uint8_t federal_compliance_ack;
    char country[32];
    char state_region[32];
};

struct UserDatabase {
    uint32_t version;
    uint8_t oobe_complete;
    User accounts[kMaxUsers];
};

void initialize(UserDatabase* database);
bool first_boot(const UserDatabase* database);
bool create(UserDatabase* database, const char* name, const char* display_name, bool administrator);
bool set_password(User* user, const char* password);
bool verify_password(const User* user, const char* password);
User* find(UserDatabase* database, const char* name);
void run_oobe(UserDatabase* database, char* out_password = nullptr, size_t out_cap = 0);
bool save_database(trist::fs::Volume* vol, const UserDatabase* database);
bool load_database(trist::fs::Volume* vol, UserDatabase* database);
void show_accounts(const UserDatabase* database);
void show_groups();

// Signed-in user session & Federal/Regional Age Assurance helpers
void set_active_user(User* user);
User* active_user();
void set_active_database(UserDatabase* database);
UserDatabase* active_database();
bool is_california_region(const char* country, const char* state_region);
bool is_united_kingdom_region(const char* country, const char* state_region);
bool requires_age_assurance(const char* country, const char* state_region);
AgeBracket classify_age_bracket(uint16_t age);
const char* age_bracket_name(uint8_t bracket);
bool set_user_region_and_age(User* user, const char* country, const char* state_region, uint16_t age, bool age_supplied);

} // namespace trist::users
