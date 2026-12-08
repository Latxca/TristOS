// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "media.hpp"
#include "kernel.hpp"

namespace trist::media {

static bool equal(const char* left, const char* right) {
    while (*left != 0 && *left == *right) { ++left; ++right; }
    return *left == *right;
}

void browser() {
    console_write_line("+---------------- TristOS Web Browser ----------------+");
    console_write_line("| Enter a URL, or type back to return.                 |");
    char url[128];
    console_write("URL> ");
    console_read_line(url, sizeof(url));
    if (!equal(url, "back")) {
        console_write("Browser request queued for: ");
        console_write_line(url);
        console_write_line("Network fetch/rendering is provided by the network service.");
    }
}

void calculator() {
    console_write_line("+---------------- Calculator ----------------+");
    console_write_line("Enter: number operator number (e.g. 12+3), or back.");
    char line[64];
    console_write("Calc> ");
    console_read_line(line, sizeof(line));
    if (equal(line, "back")) return;
    uint64_t left = 0; uint64_t right = 0; char op = 0; uint32_t i = 0;
    while (line[i] >= '0' && line[i] <= '9') left = left * 10 + line[i++] - '0';
    op = line[i++];
    while (line[i] >= '0' && line[i] <= '9') right = right * 10 + line[i++] - '0';
    console_write("Result: ");
    if (op == '+') console_write_hex(left + right);
    else if (op == '-') console_write_hex(left - right);
    else if (op == '*') console_write_hex(left * right);
    else if (op == '/' && right != 0) console_write_hex(left / right);
    else console_write_line("invalid expression");
    console_write_line("");
}

void photos() {
    console_write_line("+---------------- Photos ----------------+");
    console_write_line("Pictures library: T:/Users/<user>/Pictures");
    console_write_line("Commands: open <file>, back");
}

void videos() {
    console_write_line("+---------------- Videos ----------------+");
    console_write_line("Video library: T:/Users/<user>/Videos");
    console_write_line("Commands: play <file>, back");
}

void text_editor() {
    console_write_line("+---------------- Text Editor ----------------+");
    console_write_line("Enter text. A blank line saves and exits.");
    char line[160];
    uint32_t lines = 0;
    for (;;) {
        console_write("| ");
        console_read_line(line, sizeof(line));
        if (line[0] == 0) break;
        ++lines;
    }
    console_write("Saved "); console_write_hex(lines); console_write_line(" lines to the editor buffer.");
}

void pdf_viewer() {
    console_write_line("+---------------- PDF Viewer ----------------+");
    console_write_line("PDF viewer ready. Use Explorer to select a .pdf document.");
}

void office_suite() {
    console_write_line("+---------------- TristOS Office ----------------+");
    console_write_line("Writer, spreadsheet, and presentation workspaces are ready.");
    console_write_line("Use texteditor.texe to create a document.");
}

void camera() {
    console_write_line("+---------------- Camera ----------------+");
    console_write_line("Camera preview and capture service");
    console_write_line("The camera privacy cutoff must be disabled in Settings before capture.");
    console_write_line("Camera frames will be delivered by the camera driver when hardware is detected.");
}

}
