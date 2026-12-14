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
    {"DevTools Intermediate CA (Smallstep)", kDevIntermediatePem, Kind::IntermediateAuthority, true, false}
};

static bool equal(const char* left, const char* right) {
    if (left == nullptr || right == nullptr) return false;
    while (*left != 0 && *left == *right) { ++left; ++right; }
    return *left == *right;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
    if (c >= '0' && c <= '9') return 52 + (c - '0');
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static void print_hex_bytes(const uint8_t* data, size_t len) {
    static constexpr char hex[] = "0123456789abcdef";
    char buf[65]{};
    const size_t n = (len > 32) ? 32 : len;
    for (size_t i = 0; i < n; ++i) {
        buf[i * 2] = hex[(data[i] >> 4) & 0xF];
        buf[i * 2 + 1] = hex[data[i] & 0xF];
    }
    buf[n * 2] = '\0';
    console_write(buf);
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

bool decode_pem_to_der(const char* pem, uint8_t* out_der, size_t capacity, size_t* out_len) {
    if (out_len) *out_len = 0;
    if (!pem || !out_der || capacity == 0) return false;

    const char* p = pem;
    // Skip until first newline after -----BEGIN
    while (*p != '\0' && *p != '\n') ++p;
    if (*p == '\n') ++p;

    uint32_t acc = 0;
    int bits = 0;
    size_t written = 0;

    while (*p != '\0') {
        if (*p == '-' && p[1] == '-') break; // -----END
        if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') { ++p; continue; }
        if (*p == '=') break;
        const int v = b64_val(*p);
        if (v < 0) return false;
        acc = (acc << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (written >= capacity) return false;
            out_der[written++] = static_cast<uint8_t>((acc >> bits) & 0xFFu);
        }
        ++p;
    }

    if (out_len) *out_len = written;
    return written > 0;
}

bool inspect_pem(const char* pem, TristX509Info* out_info, uint8_t out_sha256[32]) {
    if (!pem || !out_info) return false;
    uint8_t der[1024]{};
    size_t der_len = 0;
    if (!decode_pem_to_der(pem, der, sizeof(der), &der_len)) {
        return false;
    }
    if (out_sha256) {
        trist_sha256(der, der_len, out_sha256);
    }
    return trist_x509_inspect_der(der, der_len, out_info) == 0 && out_info->valid != 0;
}

void show(const Store* store) {
    console_write_line("Built-in certificate trust store:");
    if (store == nullptr) return;
    for (size_t i = 0; i < store->count; ++i) {
        console_write("  [");
        console_write_hex(i + 1);
        console_write("] ");
        console_write(store->certificates[i].name);
        console_write_line(store->certificates[i].revoked ? " [revoked]" : " [trusted]");

        TristX509Info x509{};
        uint8_t digest[32]{};
        if (inspect_pem(store->certificates[i].pem, &x509, digest)) {
            console_write("      X.509 v"); console_write_dec(x509.version);
            console_write(" Subject CN="); console_write(x509.subject_cn);
            console_write(" | Issuer CN="); console_write_line(x509.issuer_cn);
            console_write("      CA="); console_write(x509.is_ca ? "true" : "false");
            console_write(" Serial="); console_write(x509.serial_hex);
            console_write(" SHA256="); print_hex_bytes(digest, 16); console_write_line("...");
        } else {
            uint8_t digest2[32]{};
            size_t plen = 0;
            while (store->certificates[i].pem[plen] != '\0') ++plen;
            trist_sha256(reinterpret_cast<const uint8_t*>(store->certificates[i].pem), plen, digest2);
            console_write("      TristOS Native Cert SHA256="); print_hex_bytes(digest2, 16); console_write_line("...");
        }
    }
}

void certmgr_ui(const Store* store) {
    console_write_line("+---------------- certmgr.texe (X.509 & Trust Store) ----------------+");
    show(store);
}

} // namespace trist::certs
