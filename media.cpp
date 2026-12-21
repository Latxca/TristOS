// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "media.hpp"
#include "audio.hpp"
#include "devices.hpp"
#include "drivers/camera.hpp"
#include "drivers/fb_console.hpp"
#include "fs.hpp"
#include "kernel.hpp"
#include "video.hpp"
#include "web.hpp"

namespace trist::media {

namespace {

bool equal(const char* left, const char* right) {
    if (!left || !right) return false;
    while (*left != 0 && *left == *right) { ++left; ++right; }
    return *left == *right;
}

bool begins_with(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    while (*prefix != 0 && *s == *prefix) { ++s; ++prefix; }
    return *prefix == 0;
}

void copy_str(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

bool eval_calc_expr(const char* expr, int64_t& out_val) {
    size_t i = 0;
    auto skip_ws = [&]() { while (expr[i] == ' ' || expr[i] == '\t') ++i; };
    auto parse_num = [&](int64_t& n) -> bool {
        skip_ws();
        bool neg = false;
        if (expr[i] == '-') { neg = true; ++i; }
        if (expr[i] < '0' || expr[i] > '9') return false;
        int64_t v = 0;
        while (expr[i] >= '0' && expr[i] <= '9') {
            v = v * 10 + (expr[i++] - '0');
        }
        n = neg ? -v : v;
        return true;
    };

    int64_t acc = 0;
    if (!parse_num(acc)) return false;
    for (;;) {
        skip_ws();
        const char op = expr[i];
        if (op == '\0') break;
        if (op != '+' && op != '-' && op != '*' && op != '/' && op != '%') return false;
        ++i;
        int64_t rhs = 0;
        if (!parse_num(rhs)) return false;
        if (op == '+') acc += rhs;
        else if (op == '-') acc -= rhs;
        else if (op == '*') acc *= rhs;
        else if (op == '/') { if (rhs == 0) return false; acc /= rhs; }
        else if (op == '%') { if (rhs == 0) return false; acc %= rhs; }
    }
    out_val = acc;
    return true;
}

} // namespace

void browser() {
    web::browser_ui();
}

void calculator() {
    console_write_line("+---------------- calculator.texe ----------------+");
    console_write_line("Supports chained +, -, *, /, % (e.g. 12*4+8). Type 'back' to exit.");
    for (;;) {
        char line[96];
        console_write("Calc> ");
        console_read_line(line, sizeof(line));
        if (line[0] == 0 || equal(line, "back") || equal(line, "exit")) return;

        int64_t result = 0;
        if (!eval_calc_expr(line, result)) {
            console_write_line("Invalid expression or division by zero.");
            continue;
        }
        console_write("Result: ");
        if (result < 0) {
            console_write("-");
            console_write_dec(static_cast<uint64_t>(-result));
        } else {
            console_write_dec(static_cast<uint64_t>(result));
        }
        console_write(" (0x");
        console_write_hex(static_cast<uint64_t>(result));
        console_write_line(")");
    }
}

void photos() {
    console_write_line("+---------------- photos.texe ----------------+");
    console_write_line("Pictures library: T:\\Users\\<user>\\Pictures");
    console_write_line("Commands: list, preview, back");
    for (;;) {
        char cmd[64];
        console_write("Photos> ");
        console_read_line(cmd, sizeof(cmd));
        if (cmd[0] == 0 || equal(cmd, "back") || equal(cmd, "exit")) return;
        if (equal(cmd, "list")) {
            auto* vol = active_volume();
            if (vol && vol->mounted) {
                for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
                    if (vol->records[i].in_use && vol->records[i].type == fs::EntryType::File) {
                        console_write("  ");
                        console_write(vol->records[i].name);
                        console_write(" ("); console_write_dec(vol->records[i].size_bytes); console_write_line(" B)");
                    }
                }
            }
        } else if (equal(cmd, "preview")) {
            console_write_line("Rendering test 16x4 gradient preview:");
            video::run_codec_self_test();
        } else {
            console_write_line("Unknown command.");
        }
    }
}

void videos() {
    console_write_line("+---------------- videos.texe ----------------+");
    console_write_line("Codecs: H.264 H.265 VP8 VP9 AV1 (I420 / NV12)");
    console_write_line("Running cros-codecs bitstream + I420->BGRA pipeline test...");
    video::run_codec_self_test();
}

void text_editor() {
    console_write_line("+---------------- texteditor.texe ----------------+");
    auto* vol = active_volume();
    char path[128] = "/ProgramData/Shared/notes.txt";
    console_write("File path (Enter for "); console_write(path); console_write("): ");
    char input_path[128];
    console_read_line(input_path, sizeof(input_path));
    if (input_path[0] != 0) {
        if ((input_path[0] == 'T' || input_path[0] == 't') && input_path[1] == ':') {
            copy_str(path, sizeof(path), input_path + 2);
        } else if (input_path[0] == '/') {
            copy_str(path, sizeof(path), input_path);
        } else {
            copy_str(path, sizeof(path), "/ProgramData/Shared/");
            size_t len = 0;
            while (path[len] != '\0') ++len;
            copy_str(path + len, sizeof(path) - len, input_path);
        }
        for (size_t i = 0; path[i] != '\0'; ++i) if (path[i] == '\\') path[i] = '/';
    }

    static char doc_buf[4096];
    size_t doc_len = 0;
    if (vol && vol->mounted) {
        const fs::FileRecord* rec = fs::find_path(vol, path);
        if (rec && rec->type == fs::EntryType::File && rec->size_bytes > 0) {
            const size_t to_read = (rec->size_bytes < sizeof(doc_buf) - 1) ? static_cast<size_t>(rec->size_bytes) : (sizeof(doc_buf) - 1);
            if (fs::read_file_bytes(vol, path, 0, to_read, doc_buf, &doc_len) == fs::Status::Ok) {
                doc_buf[doc_len] = '\0';
                console_write_line("--- Existing File Contents ---");
                console_write_line(doc_buf);
                console_write_line("------------------------------");
            }
        }
    }

    console_write_line("Type lines to append (blank line saves & exits; ':clear' wipes buffer):");
    for (;;) {
        char line[160];
        console_write("| ");
        console_read_line(line, sizeof(line));
        if (line[0] == 0) break;
        if (equal(line, ":clear")) {
            doc_len = 0;
            doc_buf[0] = '\0';
            console_write_line("[buffer cleared]");
            continue;
        }
        for (size_t i = 0; line[i] != '\0' && doc_len + 2 < sizeof(doc_buf); ++i) {
            doc_buf[doc_len++] = line[i];
        }
        if (doc_len + 1 < sizeof(doc_buf)) doc_buf[doc_len++] = '\n';
        doc_buf[doc_len] = '\0';
    }

    if (vol && vol->mounted) {
        fs::FileHandle* h = nullptr;
        if (fs::open(vol, path, fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &h) == fs::Status::Ok) {
            size_t written = 0;
            (void)fs::write(vol, h, doc_len, doc_buf, &written);
            (void)fs::close(vol, h);
            (void)fs::sync(vol);
            console_write("Saved "); console_write_dec(written);
            console_write(" bytes to T:"); console_write_line(path);
            return;
        }
    }
    console_write_line("Could not write file to T: volume.");
}

void pdf_viewer() {
    console_write_line("+---------------- pdfviewer.texe ----------------+");
    console_write("PDF path on T: (e.g. /ProgramData/Shared/doc.pdf): ");
    char path[128];
    console_read_line(path, sizeof(path));
    if (path[0] == 0) return;

    auto* vol = active_volume();
    if (!vol || !vol->mounted) {
        console_write_line("Volume T: unavailable.");
        return;
    }
    uint8_t buf[1024]{};
    size_t rd = 0;
    if (fs::read_file_bytes(vol, path, 0, sizeof(buf) - 1, buf, &rd) != fs::Status::Ok || rd < 5) {
        console_write_line("PDF file not found or unreadable.");
        return;
    }
    buf[rd] = '\0';
    const char* s = reinterpret_cast<const char*>(buf);
    if (!begins_with(s, "%PDF-")) {
        console_write_line("Invalid PDF signature (missing %PDF- header).");
        return;
    }
    console_write("PDF header verified: ");
    for (size_t i = 0; i < 8 && s[i] != '\r' && s[i] != '\n'; ++i) {
        char ch[2] = {s[i], '\0'};
        console_write(ch);
    }
    console_write_line("");
    console_write("Bytes read: "); console_write_dec(rd); console_write_line("");
}

void office_suite() {
    console_write_line("+---------------- office.texe (TristOS Office) ----------------+");
    console_write_line("  1 - TristOS Writer (launch texteditor)");
    console_write_line("  2 - TristOS Calc (launch calculator)");
    console_write_line("  0 - Back");
    console_write("office> ");
    char opt[16];
    console_read_line(opt, sizeof(opt));
    if (equal(opt, "1")) text_editor();
    else if (equal(opt, "2")) calculator();
}

void camera() {
    console_write_line("+---------------- camera.texe (UVC / Generic Camera) ----------------+");
    drivers::camera::show_status();
    if (!devices::camera_enabled()) {
        console_write_line("Camera is disabled or privacy cutoff is ON (toggle in Settings > Security or 'CAMERA unmute').");
        return;
    }
    console_write_line("Camera active. Capturing frame via Generic UVC / Capture driver...");
    static uint32_t cam_frame[96 * 64]{};
    uint32_t fw = 96, fh = 64;
    if (drivers::camera::capture_frame(cam_frame, 96 * 64, &fw, &fh)) {
        if (drivers::fb_console::is_active()) {
            drivers::fb_console::blit_argb_px(420, 120, fw, fh, cam_frame);
        }
        (void)audio::play_tone(880, 60);
        console_write("Captured live frame: ");
        console_write_dec(fw); console_write("x"); console_write_dec(fh);
        console_write(" (frames="); console_write_dec(drivers::camera::status().frames_captured);
        console_write_line(")");
    } else {
        char cam_msg[64]{};
        (void)devices::capture_camera_frame(96, 64, cam_frame, cam_msg, sizeof(cam_msg));
        console_write_line(cam_msg);
    }
}

} // namespace trist::media
