// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "certs.hpp"
#include "kernel.hpp"

namespace trist::certs {

static constexpr char kTristOsRootPem[] =
"-----BEGIN TRISTOS CERTIFICATE-----\n"
"TristOS Built-in Root Authority\n"
"Subject: CN=TristOS Root Authority, O=Aaron Sumler\n"
"Usage: system signing, update verification\n"
"-----END TRISTOS CERTIFICATE-----\n";

static constexpr char kTristOsSystemPem[] =
"-----BEGIN TRISTOS CERTIFICATE-----\n"
"TristOS System Signing Authority\n"
"Subject: CN=TristOS System Signing, O=Aaron Sumler\n"
"Issuer: CN=TristOS Root Authority\n"
"Usage: signed system applications and updates\n"
"-----END TRISTOS CERTIFICATE-----\n";

static constexpr char kDevIntermediatePem[] =
"-----BEGIN CERTIFICATE-----\n"
"MIIBxjCCAWugAwIBAgIQAYoOWhdChUmmKzlc0DWcWDAKBggqhkjOPQQDAjAcMRow\n"
"GAYDVQQDExFTbWFsbHN0ZXAgUm9vdCBDQTAeFw0xODExMDIyMzU0MTNaFw0yODEw\n"
"MzAyMzU0MTNaMCQxIjAgBgNVBAMTGVNtYWxsc3RlcCBJbnRlcm1lZGlhdGUgQ0Ew\n"
"WTATBgcqhkjOPQIBBggqhkjOPQMBBwNCAASxvIWme8/yDAxkR63KgSYkpN7mHKBH\n"
"k5c8S+uzba4xWbaxZtEZ9NNhEIAgYFZ9/3ThrzLOsuGwRCvPTaD5iycQo4GGMIGD\n"
"MA4GA1UdDwEB/wQEAwIBpjAdBgNVHSUEFjAUBggrBgEFBQcDAQYIKwYBBQUHAwIw\n"
"EgYDVR0TAQH/BAgwBgEB/wIBADAdBgNVHQ4EFgQU8dKIy5ZLH2h3ihWgqjcpoo5e\n"
"q3YwHwYDVR0jBBgwFoAU0IpOvAyBnn9UhDqOQzXnfEU3aYMwCgYIKoZIzj0EAwID\n"
"SQAwRgIhANXlcktuaEvORhgRvzQ6vVNgvpqCEXW3CcCHjUl1xSdaAiEAmakkpfFq\n"
"VsT5PqPnTRgOWlFESRhQ9btl6nQ+2Lt/S5A=\n"
"-----END CERTIFICATE-----\n";

static constexpr Certificate kBuiltinCertificates[] = {
    {"TristOS Root Authority", kTristOsRootPem, Kind::RootAuthority, true, false},
    {"TristOS System Signing Authority", kTristOsSystemPem, Kind::SystemSigning, true, false},
    {"DevTools Intermediate CA", kDevIntermediatePem, Kind::IntermediateAuthority, true, false}
};

static bool equal(const char* left, const char* right) {
    if (left == nullptr || right == nullptr) return false;
    while (*left != 0 && *left == *right) { ++left; ++right; }
    return *left == *right;
}

void initialize(Store* store) {
    if (store == nullptr) return;
    store->certificates = kBuiltinCertificates;
    store->count = sizeof(kBuiltinCertificates) / sizeof(kBuiltinCertificates[0]);
}

const Certificate* find(const Store* store, const char* name) {
    if (store == nullptr) return nullptr;
    for (size_t i = 0; i < store->count; ++i)
        if (equal(store->certificates[i].name, name)) return &store->certificates[i];
    return nullptr;
}

bool is_trusted(const Store* store, const char* pem) {
    if (store == nullptr || pem == nullptr) return false;
    for (size_t i = 0; i < store->count; ++i)
        if (!store->certificates[i].revoked && equal(store->certificates[i].pem, pem)) return true;
    return false;
}

bool is_system_signing_certificate(const Store* store, const char* pem) {
    if (store == nullptr || pem == nullptr) return false;
    for (size_t i = 0; i < store->count; ++i)
        if (store->certificates[i].kind == Kind::SystemSigning && !store->certificates[i].revoked && equal(store->certificates[i].pem, pem)) return true;
    return false;
}

void show(const Store* store) {
    console_write_line("Built-in certificate store:");
    if (store == nullptr) return;
    for (size_t i = 0; i < store->count; ++i) {
        console_write("  ");
        console_write(store->certificates[i].name);
        console_write_line(store->certificates[i].revoked ? " [revoked]" : " [trusted]");
    }
}

}
