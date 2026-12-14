// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#pragma once

#include <stddef.h>
#include <stdint.h>

namespace trist::web {

struct UrlInfo {
    bool https;
    uint16_t port;
    char host[96];
    char path[160];
};

struct SecurityState {
    bool secure_scheme;
    bool certificate_checked;
    bool certificate_trusted;
    bool connection_authenticated;
};

bool parse_url(const char* url, UrlInfo* info);
SecurityState check_connection(const UrlInfo* info, const char* certificate_pem);
size_t render_css_preview(const char* css, char* output, size_t capacity);
bool execute_javascript_sandbox(const char* source, char* output, size_t capacity);
void browser_ui();

} // namespace trist::web
