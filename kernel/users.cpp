// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "users.hpp"
#include "clock.hpp"
#include "crypto.hpp"
#include "kernel.hpp"
#include "storage.hpp"

namespace trist::users {

namespace {

User* g_active_user_ptr = nullptr;
UserDatabase* g_active_db_ptr = nullptr;

struct UserV1 {
    char name[24];
    char display_name[32];
    uint32_t groups;
    uint32_t permissions;
    uint64_t password_hash[4];
    uint8_t hidden;
    uint8_t enabled;
};

struct UserDatabaseV1 {
    uint32_t version;
    uint8_t oobe_complete;
    UserV1 accounts[kMaxUsers];
};

char lower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool same_text_ci(const char* left, const char* right) {
    if (!left || !right) return false;
    uint32_t i = 0;
    while (left[i] != 0 && lower_ch(left[i]) == lower_ch(right[i])) ++i;
    return left[i] == 0 && right[i] == 0;
}

void trim_ascii(char* buf) {
    if (!buf) return;
    size_t start = 0;
    while (buf[start] == ' ' || buf[start] == '\t') ++start;
    size_t len = 0;
    while (buf[start + len] != '\0') ++len;
    while (len > 0 && (buf[start + len - 1] == ' ' || buf[start + len - 1] == '\t')) --len;
    for (size_t i = 0; i < len; ++i) buf[i] = buf[start + i];
    buf[len] = '\0';
}

bool parse_age_value(const char* text, uint16_t* out_age) {
    if (!text || text[0] == '\0' || !out_age) return false;
    uint32_t val = 0;
    for (size_t i = 0; text[i] != '\0'; ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        val = val * 10u + static_cast<uint32_t>(text[i] - '0');
        if (val > 125u) return false;
    }
    if (val == 0u || val > 125u) return false;
    *out_age = static_cast<uint16_t>(val);
    return true;
}

void clear_user_compliance_fields(User* u) {
    if (!u) return;
    u->age = 0;
    u->age_provided = 0;
    u->age_signal_required = 0;
    u->age_bracket = static_cast<uint8_t>(AgeBracket::Unknown);
    u->is_adult = 0;
    u->coppa_under_13 = 0;
    u->federal_compliance_ack = 0;
    for (size_t i = 0; i < sizeof(u->country); ++i) u->country[i] = 0;
    for (size_t i = 0; i < sizeof(u->state_region); ++i) u->state_region[i] = 0;
}

void normalize_country_and_state(const char* raw_country, const char* raw_state,
                                 char* out_country, size_t country_cap,
                                 char* out_state, size_t state_cap) {
    auto copy_c = [](char* dst, size_t cap, const char* src) {
        size_t i = 0;
        if (src) {
            while (src[i] != '\0' && i + 1 < cap) {
                dst[i] = src[i];
                ++i;
            }
        }
        if (cap > 0) dst[i] = '\0';
    };

    char cbuf[32]{};
    char sbuf[32]{};
    copy_c(cbuf, sizeof(cbuf), raw_country);
    copy_c(sbuf, sizeof(sbuf), raw_state);
    trim_ascii(cbuf);
    trim_ascii(sbuf);

    if (same_text_ci(cbuf, "1") || same_text_ci(cbuf, "us") || same_text_ci(cbuf, "usa") ||
        same_text_ci(cbuf, "u.s.") || same_text_ci(cbuf, "u.s.a.") ||
        same_text_ci(cbuf, "united states") || same_text_ci(cbuf, "united states of america") ||
        same_text_ci(cbuf, "america")) {
        copy_c(out_country, country_cap, "United States");
    } else if (same_text_ci(cbuf, "2") || same_text_ci(cbuf, "uk") || same_text_ci(cbuf, "u.k.") ||
               same_text_ci(cbuf, "gb") || same_text_ci(cbuf, "great britain") ||
               same_text_ci(cbuf, "united kingdom")) {
        copy_c(out_country, country_cap, "United Kingdom");
    } else if (same_text_ci(cbuf, "england") || same_text_ci(cbuf, "scotland") ||
               same_text_ci(cbuf, "wales") || same_text_ci(cbuf, "northern ireland")) {
        copy_c(out_country, country_cap, "United Kingdom");
        if (sbuf[0] == '\0') copy_c(sbuf, sizeof(sbuf), cbuf);
    } else if (same_text_ci(cbuf, "california") || same_text_ci(cbuf, "cailfona") || same_text_ci(cbuf, "ca")) {
        // Handle users entering California directly at the country prompt
        copy_c(out_country, country_cap, "United States");
        if (sbuf[0] == '\0') copy_c(sbuf, sizeof(sbuf), "California");
    } else if (same_text_ci(cbuf, "3") || same_text_ci(cbuf, "canada")) {
        copy_c(out_country, country_cap, "Canada");
    } else if (same_text_ci(cbuf, "4") || same_text_ci(cbuf, "eu") || same_text_ci(cbuf, "european union")) {
        copy_c(out_country, country_cap, "European Union");
    } else if (same_text_ci(cbuf, "5")) {
        copy_c(out_country, country_cap, "Other");
    } else {
        copy_c(out_country, country_cap, cbuf);
    }

    if (same_text_ci(out_country, "United States") &&
        (same_text_ci(sbuf, "ca") || same_text_ci(sbuf, "calif") || same_text_ci(sbuf, "calif.") ||
         same_text_ci(sbuf, "california") || same_text_ci(sbuf, "cailfona"))) {
        copy_c(out_state, state_cap, "California");
    } else if (sbuf[0] == '\0' && same_text_ci(out_country, "United Kingdom")) {
        copy_c(out_state, state_cap, "United Kingdom");
    } else if (sbuf[0] == '\0') {
        copy_c(out_state, state_cap, "Unspecified");
    } else {
        copy_c(out_state, state_cap, sbuf);
    }
}

} // namespace

static void copy_text(char* destination, const char* source, uint32_t limit) {
    uint32_t i = 0;
    for (; i + 1 < limit && source[i] != 0; ++i) destination[i] = source[i];
    destination[i] = 0;
}

static bool same_text(const char* left, const char* right) {
    if (!left || !right) return false;
    uint32_t i = 0;
    while (left[i] != 0 && left[i] == right[i]) ++i;
    return left[i] == 0 && right[i] == 0;
}

void initialize(UserDatabase* database) {
    database->version = kUserDbVersion;
    database->oobe_complete = 0;
    for (uint32_t i = 0; i < kMaxUsers; ++i) {
        database->accounts[i].enabled = 0;
        clear_user_compliance_fields(&database->accounts[i]);
    }
    copy_text(database->accounts[0].name, "administrator", sizeof(database->accounts[0].name));
    copy_text(database->accounts[0].display_name, "Administrator", sizeof(database->accounts[0].display_name));
    database->accounts[0].groups = kGroupAdmins;
    database->accounts[0].permissions = kPermissionRead | kPermissionWrite | kPermissionExecute | kPermissionManageUsers;
    database->accounts[0].hidden = 1;
}

static void hash_password(const char* password, uint64_t output[4]) {
    output[0] = 0x243f6a8885a308d3ULL;
    output[1] = 0x13198a2e03707344ULL;
    output[2] = 0xa4093822299f31d0ULL;
    output[3] = 0x082efa98ec4e6c89ULL;
    for (uint32_t i = 0; password[i] != 0; ++i) {
        for (uint32_t lane = 0; lane < 4; ++lane) {
            output[lane] ^= static_cast<uint8_t>(password[i]) + lane;
            output[lane] *= 0x100000001b3ULL;
            output[lane] ^= output[lane] >> 29;
        }
    }
}

bool first_boot(const UserDatabase* database) {
    return database != nullptr && database->oobe_complete == 0;
}

bool set_password(User* user, const char* password) {
    if (user == nullptr || password == nullptr || password[0] == 0) return false;
    hash_password(password, user->password_hash);
    return true;
}

bool verify_password(const User* user, const char* password) {
    if (user == nullptr || password == nullptr || password[0] == 0) return false;
    uint64_t digest[4]{};
    hash_password(password, digest);
    uint64_t diff = 0;
    for (size_t i = 0; i < 4; ++i) {
        diff |= (digest[i] ^ user->password_hash[i]);
    }
    return diff == 0;
}

User* find(UserDatabase* database, const char* name) {
    if (!database || !name) return nullptr;
    for (uint32_t i = 0; i < kMaxUsers; ++i)
        if (database->accounts[i].enabled && !database->accounts[i].hidden && same_text(database->accounts[i].name, name)) {
            return &database->accounts[i];
        }
    return nullptr;
}

bool create(UserDatabase* database, const char* name, const char* display_name, bool administrator) {
    if (!database || !name || name[0] == 0) return false;
    for (uint32_t i = 1; i < kMaxUsers; ++i) {
        if (!database->accounts[i].enabled) {
            copy_text(database->accounts[i].name, name, sizeof(database->accounts[i].name));
            copy_text(database->accounts[i].display_name, display_name, sizeof(database->accounts[i].display_name));
            database->accounts[i].groups = administrator ? kGroupAdmins : kGroupUsers;
            database->accounts[i].permissions = administrator ? (kPermissionRead | kPermissionWrite | kPermissionExecute | kPermissionManageUsers) : (kPermissionRead | kPermissionExecute);
            database->accounts[i].hidden = 0;
            database->accounts[i].enabled = 1;
            clear_user_compliance_fields(&database->accounts[i]);
            return true;
        }
    }
    return false;
}

void set_active_user(User* user) {
    g_active_user_ptr = user;
}

User* active_user() {
    return g_active_user_ptr;
}

void set_active_database(UserDatabase* database) {
    g_active_db_ptr = database;
}

UserDatabase* active_database() {
    return g_active_db_ptr;
}

bool is_california_region(const char* country, const char* state_region) {
    if (same_text_ci(state_region, "California") || same_text_ci(state_region, "CA") ||
        same_text_ci(state_region, "Cailfona")) {
        return country == nullptr || country[0] == '\0' ||
               same_text_ci(country, "United States") || same_text_ci(country, "US") ||
               same_text_ci(country, "USA");
    }
    return false;
}

bool is_united_kingdom_region(const char* country, const char* state_region) {
    (void)state_region;
    return same_text_ci(country, "United Kingdom") || same_text_ci(country, "UK") ||
           same_text_ci(country, "GB") || same_text_ci(country, "Great Britain") ||
           same_text_ci(state_region, "United Kingdom") || same_text_ci(state_region, "UK");
}

bool requires_age_assurance(const char* country, const char* state_region) {
    return is_california_region(country, state_region) || is_united_kingdom_region(country, state_region);
}

AgeBracket classify_age_bracket(uint16_t age) {
    if (age == 0) return AgeBracket::Unknown;
    if (age < 13) return AgeBracket::Under13;
    if (age <= 15) return AgeBracket::Age13To15;
    if (age <= 17) return AgeBracket::Age16To17;
    return AgeBracket::Adult18Plus;
}

const char* age_bracket_name(uint8_t bracket) {
    switch (static_cast<AgeBracket>(bracket)) {
        case AgeBracket::Under13: return "Under 13 (<13)";
        case AgeBracket::Age13To15: return "13-15";
        case AgeBracket::Age16To17: return "16-17";
        case AgeBracket::Adult18Plus: return "18+ (Adult)";
        default: return "Not Specified";
    }
}

bool set_user_region_and_age(User* user, const char* raw_country, const char* raw_state,
                             uint16_t age, bool age_supplied) {
    if (!user) return false;
    char norm_country[32]{};
    char norm_state[32]{};
    normalize_country_and_state(raw_country, raw_state,
                                norm_country, sizeof(norm_country),
                                norm_state, sizeof(norm_state));
    const bool req_age = requires_age_assurance(norm_country, norm_state);
    if (req_age && (!age_supplied || age == 0 || age > 125)) {
        return false;
    }

    copy_text(user->country, norm_country, sizeof(user->country));
    copy_text(user->state_region, norm_state, sizeof(user->state_region));
    user->age_signal_required = req_age ? 1 : 0;

    if (age_supplied && age >= 1 && age <= 125) {
        user->age = age;
        user->age_provided = 1;
        user->age_bracket = static_cast<uint8_t>(classify_age_bracket(age));
        user->is_adult = (age >= 18) ? 1 : 0;
        user->coppa_under_13 = (age < 13) ? 1 : 0;
    } else {
        user->age = 0;
        user->age_provided = 0;
        user->age_bracket = static_cast<uint8_t>(AgeBracket::Unknown);
        user->is_adult = 0;
        user->coppa_under_13 = 0;
    }
    return true;
}

void run_oobe(UserDatabase* database, char* out_password, size_t out_cap) {
    char username[24];
    char display_name[32];
    char raw_country[32];
    char raw_state[32];
    char norm_country[32];
    char norm_state[32];
    char age_buf[16];
    char ack_buf[16];
    char date_time[32];
    char password[64];
    char confirmation[64];
    console_write_line("");
    console_write_line("TristOS first-boot experience (OOBE)");
    console_write_line("------------------------------------");
    console_write_line("Federal Law & Regional Privacy Compliance:");
    console_write_line("  - US COPPA (15 U.S.C. 6501): telemetry OFF by default; <13 minor safety.");
    console_write_line("  - US Section 508 / CVAA: accessibility contrast & audio/visual support.");
    console_write_line("  - US EAR & FCC Part 15: local ChaCha20 storage & wireless radio notice.");
    console_write_line("  - CA AB 1043 / UK Online Safety Act: OS Age API assurance where required.");
    for (;;) {
        console_write("Accept Federal Law & Privacy Compliance terms? [Y/n]: ");
        console_read_line(ack_buf, sizeof(ack_buf));
        trim_ascii(ack_buf);
        if (ack_buf[0] == '\0' || lower_ch(ack_buf[0]) == 'y') break;
        console_write_line("Acceptance is required to set up TristOS in compliance with law.");
    }

    console_write_line("");
    console_write_line("Create your TristOS administrator account.");

    console_write("Detected storage devices: ");
    console_write_hex(storage::device_count());
    console_write_line("");
    for (size_t i = 0; i < storage::device_count(); ++i) {
        const auto* dev = storage::get_device_by_index(i);
        if (dev) {
            console_write("  - ");
            console_write(dev->info().name);
            console_write(" (sectors: 0x");
            console_write_hex(dev->info().block_count);
            console_write_line(")");
        }
    }

    do {
        console_write("Username: ");
        console_read_line(username, sizeof(username));
    } while (username[0] == 0);
    do {
        console_write("Display name: ");
        console_read_line(display_name, sizeof(display_name));
    } while (display_name[0] == 0);

    console_write_line("Select your Country/Region:");
    console_write_line("  [1] United States  [2] United Kingdom  [3] Canada  [4] European Union  [5] Other");
    do {
        console_write("Country (name, code, or 1-5): ");
        console_read_line(raw_country, sizeof(raw_country));
        trim_ascii(raw_country);
    } while (raw_country[0] == 0);

    raw_state[0] = '\0';
    normalize_country_and_state(raw_country, "", norm_country, sizeof(norm_country), norm_state, sizeof(norm_state));
    if (same_text_ci(norm_country, "United States") && !same_text_ci(norm_state, "California")) {
        do {
            console_write("State (e.g. California / CA, Texas / TX, New York / NY): ");
            console_read_line(raw_state, sizeof(raw_state));
            trim_ascii(raw_state);
        } while (raw_state[0] == 0);
    } else if (!same_text_ci(norm_state, "California")) {
        console_write("State / County / Region (optional, Enter to skip): ");
        console_read_line(raw_state, sizeof(raw_state));
        trim_ascii(raw_state);
    } else {
        copy_text(raw_state, norm_state, sizeof(raw_state));
    }

    normalize_country_and_state(raw_country, raw_state, norm_country, sizeof(norm_country), norm_state, sizeof(norm_state));
    const bool age_mandatory = requires_age_assurance(norm_country, norm_state);

    uint16_t user_age = 0;
    bool age_supplied = false;
    if (age_mandatory) {
        console_write("Notice: ");
        console_write(is_california_region(norm_country, norm_state)
                          ? "California AB 1043"
                          : "United Kingdom Online Safety Act");
        console_write_line(" requires collecting user age for the OS Age API.");
        for (;;) {
            console_write("Enter user age (1-125, required): ");
            console_read_line(age_buf, sizeof(age_buf));
            trim_ascii(age_buf);
            if (parse_age_value(age_buf, &user_age)) {
                age_supplied = true;
                break;
            }
            console_write_line("Please enter a valid age between 1 and 125.");
        }
    } else {
        for (;;) {
            console_write("Enter user age (optional, 1-125, or Enter to skip): ");
            console_read_line(age_buf, sizeof(age_buf));
            trim_ascii(age_buf);
            if (age_buf[0] == '\0') break;
            if (parse_age_value(age_buf, &user_age)) {
                age_supplied = true;
                break;
            }
            console_write_line("Invalid age; enter 1-125 or press Enter to skip.");
        }
    }

    if (age_supplied && user_age < 13) {
        console_write_line("Federal COPPA Notice (15 U.S.C. 6501): Account is marked Under-13.");
        console_write_line("  Telemetry stays OFF and the OS Age API will signal Under-13 protection.");
        for (;;) {
            console_write("Parent/Guardian consent confirmed for Under-13 setup? [Y/n]: ");
            console_read_line(ack_buf, sizeof(ack_buf));
            trim_ascii(ack_buf);
            if (ack_buf[0] == '\0' || lower_ch(ack_buf[0]) == 'y') break;
            console_write_line("Parental/Guardian consent is required under COPPA for ages under 13.");
        }
    }

    console_write_line("Set date and time as HH:MM:SS DD/MM/YY (or Enter to keep RTC).");
    for (;;) {
        console_write("Date/time: ");
        console_read_line(date_time, sizeof(date_time));
        if (date_time[0] == 0) break;
        if (clock::set_from_text(date_time)) break;
        console_write_line("Invalid date/time. Try again.");
    }
    do {
        console_write("Password: ");
        console_read_line(password, sizeof(password), false);
        console_write("Confirm password: ");
        console_read_line(confirmation, sizeof(confirmation), false);
        if (password[0] == 0 || !same_text(password, confirmation)) console_write_line("Passwords must match and cannot be empty.");
    } while (password[0] == 0 || !same_text(password, confirmation));
    create(database, username, display_name, true);
    User* created = find(database, username);
    set_password(created, password);
    if (created != nullptr) {
        created->federal_compliance_ack = 1;
        (void)set_user_region_and_age(created, norm_country, norm_state, user_age, age_supplied);
    }
    if (out_password && out_cap > 0) {
        copy_text(out_password, password, static_cast<uint32_t>(out_cap));
    }
    trist::crypto::secure_zero(password, sizeof(password));
    trist::crypto::secure_zero(confirmation, sizeof(confirmation));
    database->version = kUserDbVersion;
    database->oobe_complete = 1;
    console_write("OOBE complete for ");
    console_write(norm_country);
    console_write(" / ");
    console_write(norm_state);
    if (age_supplied) {
        console_write(" (Age ");
        console_write_dec(user_age);
        console_write(", bracket=");
        console_write(age_bracket_name(created ? created->age_bracket : 0));
        console_write(")");
    }
    console_write_line(". Your administrator account is ready.");
}

bool save_database(trist::fs::Volume* vol, const UserDatabase* database) {
    if (!vol || !vol->mounted || !database) return false;
    trist::fs::FileHandle* h = nullptr;
    if (trist::fs::open(vol, "/TristOS/Config/users.db",
                        trist::fs::OpenFlags::Write | trist::fs::OpenFlags::Create | trist::fs::OpenFlags::Truncate,
                        &h) != trist::fs::Status::Ok) {
        return false;
    }
    size_t written = 0;
    const trist::fs::Status st = trist::fs::write(vol, h, sizeof(*database), database, &written);
    (void)trist::fs::close(vol, h);
    (void)trist::fs::sync(vol);
    return st == trist::fs::Status::Ok && written == sizeof(*database);
}

bool load_database(trist::fs::Volume* vol, UserDatabase* database) {
    if (!vol || !vol->mounted || !database) return false;
    UserDatabase loaded{};
    size_t rd = 0;
    if (trist::fs::read_file_bytes(vol, "/TristOS/Config/users.db", 0, sizeof(loaded), &loaded, &rd) != trist::fs::Status::Ok) {
        return false;
    }
    if (rd == sizeof(loaded) && loaded.version == kUserDbVersion && loaded.oobe_complete != 0) {
        *database = loaded;
        return true;
    }
    // Backwards-compatible migration from legacy UserDatabase v1 layout
    UserDatabaseV1 legacy{};
    if (rd == sizeof(legacy)) {
        const auto* src_bytes = reinterpret_cast<const uint8_t*>(&loaded);
        auto* dst_bytes = reinterpret_cast<uint8_t*>(&legacy);
        for (size_t i = 0; i < sizeof(legacy); ++i) dst_bytes[i] = src_bytes[i];
        if (legacy.version == kUserDbVersionV1 && legacy.oobe_complete != 0) {
            initialize(database);
            database->version = kUserDbVersion;
            database->oobe_complete = legacy.oobe_complete;
            for (uint32_t i = 0; i < kMaxUsers; ++i) {
                copy_text(database->accounts[i].name, legacy.accounts[i].name, sizeof(database->accounts[i].name));
                copy_text(database->accounts[i].display_name, legacy.accounts[i].display_name, sizeof(database->accounts[i].display_name));
                database->accounts[i].groups = legacy.accounts[i].groups;
                database->accounts[i].permissions = legacy.accounts[i].permissions;
                for (size_t h = 0; h < 4; ++h) database->accounts[i].password_hash[h] = legacy.accounts[i].password_hash[h];
                database->accounts[i].hidden = legacy.accounts[i].hidden;
                database->accounts[i].enabled = legacy.accounts[i].enabled;
                clear_user_compliance_fields(&database->accounts[i]);
            }
            return true;
        }
    }
    return false;
}

void show_accounts(const UserDatabase* database) {
    console_write_line("Local users:");
    for (uint32_t i = 0; i < kMaxUsers; ++i) {
        if (database->accounts[i].enabled && !database->accounts[i].hidden) {
            console_write("  ");
            console_write(database->accounts[i].display_name);
            console_write((database->accounts[i].groups & kGroupAdmins) != 0 ? " [admins]" : " [users]");
            if (database->accounts[i].country[0] != '\0') {
                console_write(" region=");
                console_write(database->accounts[i].country);
                console_write("/");
                console_write(database->accounts[i].state_region);
            }
            if (database->accounts[i].age_provided) {
                console_write(" age=");
                console_write_dec(database->accounts[i].age);
            }
            console_write_line("");
        }
    }
}

void show_groups() {
    console_write_line("User groups and permissions:");
    console_write_line("  users  : read, execute");
    console_write_line("  admins : read, write, execute, manage-users");
}

} // namespace trist::users
