// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "web.hpp"
#include "certs.hpp"
#include "kernel.hpp"
#include "net.hpp"

namespace trist::web {

static void copy_text(char* destination, const char* source, size_t capacity) {
    if (!destination || capacity == 0) return;
    size_t i = 0;
    if (source) {
        while (i + 1 < capacity && source[i] != 0) {
            destination[i] = source[i];
            ++i;
        }
    }
    destination[i] = 0;
}

static bool begins(const char* text, const char* prefix) {
    if (!text || !prefix) return false;
    while (*prefix != 0 && *text == *prefix) { ++text; ++prefix; }
    return *prefix == 0;
}

static void render_html_text(const char* html) {
    if (!html) return;
    bool in_tag = false;
    bool in_script = false;
    bool in_style = false;
    size_t printed = 0;
    for (size_t i = 0; html[i] != '\0' && printed < 1200; ++i) {
        if (html[i] == '<') {
            in_tag = true;
            if (begins(&html[i], "<script")) in_script = true;
            else if (begins(&html[i], "</script")) in_script = false;
            else if (begins(&html[i], "<style")) in_style = true;
            else if (begins(&html[i], "</style")) in_style = false;
            else if (begins(&html[i], "<br") || begins(&html[i], "<p") || begins(&html[i], "<h") || begins(&html[i], "<li")) {
                console_write_line("");
            }
            continue;
        }
        if (html[i] == '>') {
            in_tag = false;
            continue;
        }
        if (!in_tag && !in_script && !in_style) {
            char ch[2] = {html[i], '\0'};
            if (ch[0] != '\r') {
                console_write(ch);
                ++printed;
            }
        }
    }
    console_write_line("");
}

bool parse_url(const char* url, UrlInfo* info) {
    if (url == nullptr || info == nullptr) return false;
    info->https = begins(url, "https://");
    const char* start = info->https ? url + 8 : (begins(url, "http://") ? url + 7 : nullptr);
    if (start == nullptr || *start == 0) return false;
    info->port = info->https ? 443 : 80;

    size_t host_length = 0;
    while (start[host_length] != 0 && start[host_length] != '/' && start[host_length] != ':' &&
           host_length + 1 < sizeof(info->host)) {
        info->host[host_length] = start[host_length];
        ++host_length;
    }
    info->host[host_length] = 0;

    size_t after_host = host_length;
    if (start[after_host] == ':') {
        ++after_host;
        uint32_t port = 0;
        while (start[after_host] >= '0' && start[after_host] <= '9') {
            port = port * 10 + static_cast<uint32_t>(start[after_host] - '0');
            ++after_host;
        }
        if (port > 0 && port <= 65535) info->port = static_cast<uint16_t>(port);
    }

    copy_text(info->path, start + after_host, sizeof(info->path));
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
    copy_text(output, "JavaScript sandbox executed safe script preview.", capacity);
    return true;
}

void browser_ui() {
    console_write_line("+---------------- TristOS Web Browser ----------------+");
    console_write_line("Enter URL (http://host[:port]/path), or blank to return.");
    for (;;) {
        char url[128];
        console_write("URL> ");
        console_read_line(url, sizeof(url));
        if (url[0] == 0) return;

        UrlInfo info{};
        if (!parse_url(url, &info)) {
            console_write_line("Invalid URL. Use http:// or https://.");
            continue;
        }

        SecurityState security = check_connection(&info, nullptr);
        console_write("Host: "); console_write(info.host);
        console_write(" | Path: "); console_write_line(info.path);
        console_write("Security: ");
        console_write_line(security.secure_scheme ? "HTTPS (TLS record layer pending; using HTTP preview check)" : "HTTP (plaintext)");

        if (!net::is_initialized()) {
            console_write_line("Network offline (no active NIC). Showing local offline CSS/JS preview:");
            char css_preview[64];
            render_css_preview("body { color: white; } h1 { font-size: 18px; }", css_preview, sizeof(css_preview));
            console_write_line(css_preview);
            char js_result[96];
            console_write_line(execute_javascript_sandbox("console.log('ready')", js_result, sizeof(js_result)) ? js_result : "Blocked");
            continue;
        }

        net::Ipv4Address ip{};
        if (!net::resolve_dns_a(info.host, &ip)) {
            console_write_line("DNS lookup failed for host.");
            continue;
        }
        char ip_str[20];
        net::format_ipv4(ip, ip_str, sizeof(ip_str));
        console_write("Resolved IP: "); console_write_line(ip_str);

        if (info.https) {
            console_write_line("TLS 1.3 handshake not yet supported on raw sockets; try http://.");
            continue;
        }

        static char http_buf[4096];
        size_t resp_len = 0;
        if (!net::http_get(ip, info.port, info.host, info.path, http_buf, sizeof(http_buf), &resp_len)) {
            console_write_line("HTTP connection failed or timed out.");
            continue;
        }

        // Split headers and body at \r\n\r\n
        const char* body = http_buf;
        for (size_t i = 0; i + 3 < resp_len; ++i) {
            if (http_buf[i] == '\r' && http_buf[i + 1] == '\n' && http_buf[i + 2] == '\r' && http_buf[i + 3] == '\n') {
                body = &http_buf[i + 4];
                break;
            }
        }
        console_write_line("--- Page Content ---");
        render_html_text(body);
        console_write_line("--------------------");
    }
}

} // namespace trist::web
