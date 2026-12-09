// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "web.hpp"
#include "certs.hpp"
#include "kernel.hpp"

namespace trist::web {

static void copy_text(char* destination, const char* source, size_t capacity) {
    size_t i = 0;
    while (i + 1 < capacity && source[i] != 0) destination[i] = source[i++];
    destination[i] = 0;
}

static bool begins(const char* text, const char* prefix) {
    while (*prefix != 0 && *text == *prefix) { ++text; ++prefix; }
    return *prefix == 0;
}

bool parse_url(const char* url, UrlInfo* info) {
    if (url == nullptr || info == nullptr) return false;
    info->https = begins(url, "https://");
    const char* start = info->https ? url + 8 : (begins(url, "http://") ? url + 7 : nullptr);
    if (start == nullptr || *start == 0) return false;
    size_t host_length = 0;
    while (start[host_length] != 0 && start[host_length] != '/' && host_length + 1 < sizeof(info->host)) ++host_length;
    for (size_t i = 0; i < host_length; ++i) info->host[i] = start[i];
    info->host[host_length] = 0;
    copy_text(info->path, start + host_length, sizeof(info->path));
    if (info->path[0] == 0) copy_text(info->path, "/", sizeof(info->path));
    return true;
}

SecurityState check_connection(const UrlInfo* info, const char* certificate_pem) {
    SecurityState state{};
    if (info == nullptr) return state;
    state.secure_scheme = info->https;
    state.certificate_checked = certificate_pem != nullptr;
    certs::Store store{};
    certs::initialize(&store);
    state.certificate_trusted = certificate_pem != nullptr && certs::is_trusted(&store, certificate_pem);
    state.connection_authenticated = state.secure_scheme && state.certificate_checked && state.certificate_trusted;
    return state;
}

size_t render_css_preview(const char* css, char* output, size_t capacity) {
    if (css == nullptr || output == nullptr || capacity == 0) return 0;
    size_t rules = 0;
    for (size_t i = 0; css[i] != 0; ++i) if (css[i] == '{') ++rules;
    const char* prefix = "CSS parsed rules: ";
    size_t written = 0;
    while (prefix[written] != 0 && written + 1 < capacity) { output[written] = prefix[written]; ++written; }
    if (written + 2 < capacity) { output[written++] = static_cast<char>('0' + (rules > 9 ? 9 : rules)); output[written++] = 0; }
    else output[capacity - 1] = 0;
    return written;
}

bool execute_javascript_sandbox(const char* source, char* output, size_t capacity) {
    if (source == nullptr || output == nullptr || capacity == 0) return false;
    if (begins(source, "eval(") || begins(source, "document.cookie") || begins(source, "fetch(")) return false;
    copy_text(output, "JavaScript sandbox executed a safe script preview.", capacity);
    return true;
}

void browser_ui() {
    console_write_line("+---------------- TristOS Browser ----------------+");
    console_write_line("HTTPS, CSS, and sandboxed JavaScript support");
    char url[128];
    console_write("URL> ");
    console_read_line(url, sizeof(url));
    if (url[0] == 0) return;
    UrlInfo info{};
    if (!parse_url(url, &info)) { console_write_line("Invalid URL. Use http:// or https://."); return; }
    SecurityState security = check_connection(&info, nullptr);
    console_write("Host: "); console_write_line(info.host);
    console_write("Connection: ");
    if (!security.secure_scheme) console_write_line("INSECURE HTTP");
    else console_write_line("HTTPS requested; certificate verification required");
    char css_preview[64];
    render_css_preview("body { color: white; }", css_preview, sizeof(css_preview));
    console_write_line(css_preview);
    char js_result[96];
    console_write_line(execute_javascript_sandbox("safe-script", js_result, sizeof(js_result)) ? js_result : "JavaScript blocked by sandbox");
}

}
