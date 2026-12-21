// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "apps41.hpp"
#include "arch/x86_64/idt.hpp"
#include "audio.hpp"
#include "c_runtime.h"
#include "clock.hpp"
#include "codecs.hpp"
#include "devices.hpp"
#include "drivers/hda.hpp"
#include "drivers/bluetooth.hpp"
#include "drivers/camera.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/intel_uhd.hpp"
#include "drivers/intel_wifi.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/mic.hpp"
#include "drivers/pci.hpp"
#include "drivers/platform_intel_dell.hpp"
#include "drivers/power.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/serial.hpp"
#include "drivers/xhci.hpp"
#include "fs.hpp"
#include "hardware.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "ntfs.hpp"
#include "storage.hpp"

namespace trist::apps41 {
namespace {

bool eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    auto low = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (low(a[i]) != low(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

size_t cstr_len(const char* s) {
    size_t n = 0;
    if (s) while (s[n] != '\0') ++n;
    return n;
}

uint64_t parse_u64(const char* s, uint64_t fallback = 0) {
    if (!s || s[0] < '0' || s[0] > '9') return fallback;
    uint64_t v = 0;
    for (size_t i = 0; s[i] >= '0' && s[i] <= '9'; ++i) {
        v = v * 10ULL + static_cast<uint64_t>(s[i] - '0');
    }
    return v;
}

void write_hex_bytes(const uint8_t* data, size_t n) {
    static constexpr char kHex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; ++i) {
        char out[3] = {kHex[(data[i] >> 4) & 0xFu], kHex[data[i] & 0xFu], '\0'};
        console_write(out);
    }
}

void delay_ms_pit(uint32_t ms) {
    const uint64_t start = arch::x86_64::uptime_ms_from_pit();
    while ((arch::x86_64::uptime_ms_from_pit() - start) < ms) {
        asm volatile("hlt");
    }
}

bool poll_key(char& out_ch) {
    if (drivers::keyboard().poll_char(out_ch)) return true;
    if (drivers::serial::try_read_char(out_ch)) return true;
    return false;
}

} // namespace

// 1. paint.texe - Interactive ASCII/Pixel Canvas Studio
void run_paint_app() {
    static constexpr int W = 32;
    static constexpr int H = 10;
    char canvas[H][W];
    for (int r = 0; r < H; ++r) {
        for (int c = 0; c < W; ++c) canvas[r][c] = ' ';
    }
    int cx = W / 2, cy = H / 2;
    char brush = '#';

    for (;;) {
        console_write_line("");
        console_write_line("+---------------- paint.texe (32x10 Studio) ----------------+");
        console_write_line("  +--------------------------------+");
        for (int r = 0; r < H; ++r) {
            console_write("  |");
            for (int c = 0; c < W; ++c) {
                char cell = (r == cy && c == cx) ? '+' : canvas[r][c];
                char s[2] = {cell, '\0'};
                console_write(s);
            }
            console_write_line("|");
        }
        console_write_line("  +--------------------------------+");
        console_write("Brush='");
        char bstr[2] = {brush, '\0'};
        console_write(bstr);
        console_write("' Cmd (w/a/s/d move, p stamp, b char, c clear, save, q quit): ");

        char line[32]{};
        console_read_line(line, sizeof(line));
        if (eq_ci(line, "q") || eq_ci(line, "exit") || eq_ci(line, "back")) return;

        for (size_t i = 0; line[i] != '\0'; ++i) {
            const char ch = line[i];
            if (eq_ci(line, "clear")) {
                for (int r = 0; r < H; ++r) for (int c = 0; c < W; ++c) canvas[r][c] = ' ';
                break;
            }
            if (eq_ci(line, "save")) {
                auto* vol = active_volume();
                if (vol && vol->mounted) {
                    fs::FileHandle* fh = nullptr;
                    if (fs::open(vol, "/ProgramData/Shared/canvas.txt",
                                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &fh) == fs::Status::Ok) {
                        for (int r = 0; r < H; ++r) {
                            size_t wr = 0;
                            (void)fs::write(vol, fh, W, canvas[r], &wr);
                            (void)fs::write(vol, fh, 1, "\n", &wr);
                        }
                        (void)fs::close(vol, fh);
                        (void)fs::sync(vol);
                        console_write_line("Saved artwork to /ProgramData/Shared/canvas.txt");
                    }
                }
                break;
            }
            if (ch == 'w' && cy > 0) --cy;
            else if (ch == 's' && cy + 1 < H) ++cy;
            else if (ch == 'a' && cx > 0) --cx;
            else if (ch == 'd' && cx + 1 < W) ++cx;
            else if (ch == 'p' || ch == ' ') canvas[cy][cx] = brush;
            else if (ch == 'e') canvas[cy][cx] = ' ';
            else if (ch == 'c') {
                for (int r = 0; r < H; ++r) for (int c = 0; c < W; ++c) canvas[r][c] = ' ';
            } else if (ch == 'b' && line[i + 1] != '\0') {
                brush = line[++i];
            }
        }
    }
}

// 2. devmgr.texe - Device Manager & PCI/Laptop Hardware Inspector
void run_devmgr_app() {
    console_write_line("+---------------- devmgr.texe (Device Manager 4.1.5) ----------------+");
    hardware::show(system_info());
    drivers::hp_stream::show_summary();
    drivers::platform_intel_dell::show_summary();
    drivers::intel_uhd::show_status();
    drivers::xhci::show_ports();
    drivers::rtl8822be::show_status();
    drivers::intel_wifi::show_status();
    drivers::bluetooth::show_status();
    drivers::hda::show_status();
    drivers::mic::show_status();
    drivers::camera::show_status();
    drivers::power::show_status();

    console_write("PCI Devices ("); console_write_dec(drivers::pci::device_count()); console_write_line("):");
    for (size_t i = 0; i < drivers::pci::device_count(); ++i) {
        const auto* d = drivers::pci::get_device(i);
        if (!d) continue;
        console_write("  ");
        console_write_dec(d->bus); console_write(":");
        console_write_dec(d->slot); console_write(".");
        console_write_dec(d->func);
        console_write("  ID=");
        console_write_hex(d->vendor_id); console_write(":"); console_write_hex(d->device_id);
        console_write("  Class=");
        console_write_hex(d->class_code); console_write("/"); console_write_hex(d->subclass);
        console_write_line("");
    }

    console_write("Storage Devices ("); console_write_dec(storage::device_count()); console_write_line("):");
    for (size_t i = 0; i < storage::device_count(); ++i) {
        const auto* dev = storage::get_device_by_index(i);
        if (!dev) continue;
        console_write("  ["); console_write_dec(i); console_write("] ");
        console_write(dev->info().name);
        console_write("  "); console_write_dec(dev->info().total_bytes() / (1024ULL * 1024ULL));
        console_write_line(" MiB");
    }
}

// 3. music.texe - Chiptune Tone Sequencer & Intel HDA Audio Control
void run_music_app() {
    static constexpr uint16_t kStartupNotes[] = {523, 659, 784, 1047};
    static constexpr uint16_t kScaleNotes[]   = {262, 294, 330, 349, 392, 440, 494, 523};
    static constexpr uint16_t kAlertNotes[]   = {880, 440, 880, 440};

    for (;;) {
        console_write_line("");
        console_write_line("+---------------- music.texe (Audio & Tone Studio) ----------------+");
        drivers::hda::show_status();
        console_write_line("  1 - Play TristOS 4.1.5 Startup Jingle");
        console_write_line("  2 - Play C-Major Scale (C4..C5)");
        console_write_line("  3 - Play Security Alert Chime");
        console_write_line("  4 - Play Custom Frequency (Hz ms)");
        console_write_line("  5 - Set HDA Volume (0..100)");
        console_write_line("  6 - Toggle Speaker / Mic Privacy Cutoff");
        console_write_line("  0 - Exit");
        console_write("music> ");
        char line[32]{};
        console_read_line(line, sizeof(line));
        if (eq_ci(line, "0") || eq_ci(line, "q") || eq_ci(line, "exit")) return;

        if (eq_ci(line, "1")) {
            for (uint16_t f : kStartupNotes) (void)audio::play_tone(f, 140);
        } else if (eq_ci(line, "2")) {
            for (uint16_t f : kScaleNotes) (void)audio::play_tone(f, 120);
        } else if (eq_ci(line, "3")) {
            for (uint16_t f : kAlertNotes) (void)audio::play_tone(f, 100);
        } else if (eq_ci(line, "4")) {
            console_write("Frequency Hz (20..20000): ");
            char fbuf[16]{}; console_read_line(fbuf, sizeof(fbuf));
            console_write("Duration ms (10..2000): ");
            char mbuf[16]{}; console_read_line(mbuf, sizeof(mbuf));
            const uint16_t hz = static_cast<uint16_t>(parse_u64(fbuf, 440));
            const uint16_t ms = static_cast<uint16_t>(parse_u64(mbuf, 250));
            (void)audio::play_tone(hz, ms);
        } else if (eq_ci(line, "5")) {
            console_write("Volume % (0..100): ");
            char vbuf[16]{}; console_read_line(vbuf, sizeof(vbuf));
            drivers::hda::set_volume(static_cast<uint8_t>(parse_u64(vbuf, 75)));
        } else if (eq_ci(line, "6")) {
            const bool cur_mic = devices::microphone_enabled();
            devices::set_microphone_cutoff(cur_mic);
            console_write_line(devices::microphone_enabled() ? "Microphone: ACTIVE" : "Microphone: PRIVACY CUTOFF ON");
        }
    }
}

// 4. hexedit.texe - File & Raw Disk Sector Hex Viewer (uses C11 c_runtime)
void run_hexedit_app() {
    console_write_line("+---------------- hexedit.texe (Hex & Sector Viewer) ----------------+");
    console_write_line("  [1] Inspect TristFS T: file   [2] Inspect raw BlockDevice sector (LBA)");
    console_write("mode> ");
    char mode[8]{};
    console_read_line(mode, sizeof(mode));

    uint8_t buf[256]{};
    size_t len = 0;

    if (mode[0] == '2') {
        for (size_t i = 0; i < storage::device_count(); ++i) {
            const auto* d = storage::get_device_by_index(i);
            if (!d) continue;
            console_write("  ["); console_write_dec(i); console_write("] ");
            console_write_line(d->info().name);
        }
        console_write("Disk index: ");
        char dbuf[8]{}; console_read_line(dbuf, sizeof(dbuf));
        console_write("Sector LBA: ");
        char lbuf[24]{}; console_read_line(lbuf, sizeof(lbuf));
        auto* dev = storage::get_device_by_index(static_cast<size_t>(parse_u64(dbuf, 0)));
        if (!dev) { console_write_line("Invalid device."); return; }
        uint8_t sec[512]{};
        if (dev->read_blocks(parse_u64(lbuf, 0), 1, sec) != storage::Status::Ok) {
            console_write_line("Disk read error."); return;
        }
        for (size_t i = 0; i < 256; ++i) buf[i] = sec[i];
        len = 256;
    } else {
        auto* vol = active_volume();
        if (!vol || !vol->mounted) { console_write_line("Volume T: unavailable."); return; }
        console_write("Path on T: (e.g. /ProgramData/Shared/readme.txt): ");
        char path[128]{}; console_read_line(path, sizeof(path));
        if (path[0] == '\0') {
            const char* def_p = "/ProgramData/Shared/readme.txt";
            for (size_t i = 0; def_p[i] != '\0'; ++i) path[i] = def_p[i];
        }
        if (fs::read_file_bytes(vol, path, 0, sizeof(buf), buf, &len) != fs::Status::Ok || len == 0) {
            console_write_line("File not found or empty."); return;
        }
    }

    char line[96]{};
    for (size_t off = 0; off < len; off += 16) {
        const size_t chunk = (len - off < 16) ? (len - off) : 16;
        (void)trist_c_hex_format_line(off, buf + off, chunk, line, sizeof(line));
        console_write_line(line);
    }
    console_write("C11 CRC32=0x"); console_write_hex(trist_c_crc32(0, buf, len));
    console_write("  Adler32=0x"); console_write_hex(trist_c_adler32(buf, len));
    console_write_line("");
}

// 5. nettools.texe - Network Suite & Security Center
void run_nettools_app() {
    for (;;) {
        console_write_line("");
        console_write_line("+---------------- nettools.texe (Network & Safety Suite) ----------------+");
        net::show_status();
        drivers::rtl8822be::show_status();
        const auto& ns = net::safety_status();
        console_write("  Network Safety: ");
        console_write(ns.enabled ? "ON" : "OFF");
        console_write("  Lockout=");
        console_write(ns.tripped_disconnected ? "DISCONNECTED" : "NORMAL");
        console_write("  Incidents="); console_write_dec(ns.total_incidents);
        console_write_line("");
        console_write_line("  1-ARP  2-DHCP  3-Reconnect NIC  4-Test DDoS Safety  5-Test Worm Safety  0-Exit");
        console_write("net> ");
        char cmd[16]{}; console_read_line(cmd, sizeof(cmd));
        if (eq_ci(cmd, "0") || eq_ci(cmd, "q") || eq_ci(cmd, "exit")) return;

        if (eq_ci(cmd, "1")) {
            size_t cnt = 0;
            const auto* tbl = net::arp_table(&cnt);
            for (size_t i = 0; i < cnt; ++i) {
                if (tbl[i].valid) {
                    char ips[20]{};
                    net::format_ipv4(tbl[i].ip, ips, sizeof(ips));
                    console_write("  ARP "); console_write_line(ips);
                }
            }
        } else if (eq_ci(cmd, "2")) {
            console_write_line(net::dhcp_discover(1500) ? "DHCP renewed." : "DHCP failed/offline.");
        } else if (eq_ci(cmd, "3")) {
            console_write_line(net::reconnect_after_safety() ? "NIC reconnected." : "Safety lockout reset.");
        } else if (eq_ci(cmd, "4")) {
            net::trigger_safety_test(false);
        } else if (eq_ci(cmd, "5")) {
            net::trigger_safety_test(true);
        }
    }
}

// 6. hashutil.texe - SHA-256, HMAC-SHA256, Base64, CRC32 & RLE Utility (Rust + C11)
void run_hashutil_app() {
    console_write_line("+---------------- hashutil.texe (Crypto & Codec Suite) ----------------+");
    console_write("Input text (Enter for sample): ");
    char input[128]{};
    console_read_line(input, sizeof(input));
    if (input[0] == '\0') {
        const char* sample = "TristOS 4.1.5 Security & Codec Suite";
        for (size_t i = 0; sample[i] != '\0'; ++i) input[i] = sample[i];
    }
    const size_t len = cstr_len(input);
    const auto* bytes = reinterpret_cast<const uint8_t*>(input);

    uint8_t sha[32]{};
    trist_sha256(bytes, len, sha);
    console_write("SHA-256:     "); write_hex_bytes(sha, 32); console_write_line("");

    uint8_t mac[32]{};
    const uint8_t key[] = "TristOS41";
    trist_hmac_sha256(key, 9, bytes, len, mac);
    console_write("HMAC-SHA256: "); write_hex_bytes(mac, 32); console_write_line("");

    char b64[200]{};
    size_t b64_len = 0;
    (void)trist_base64_encode(bytes, len, b64, sizeof(b64), &b64_len);
    console_write("Base64:      "); console_write_line(b64);

    uint8_t rle[256]{};
    const size_t rle_len = trist_c_rle_compress(bytes, len, rle, sizeof(rle));
    console_write("FNV1a-64:    0x"); console_write_hex(trist_fnv1a_64(bytes, len)); console_write_line("");
    console_write("CRC32:       0x"); console_write_hex(trist_c_crc32(0, bytes, len));
    console_write("  Adler32=0x"); console_write_hex(trist_c_adler32(bytes, len));
    console_write("  RLE bytes="); console_write_dec(rle_len);
    console_write_line("");
}

// 7. clockapp.texe - World Clock, Stopwatch & Audible Countdown Timer
void run_clock_app() {
    for (;;) {
        const auto& dt = clock::now();
        console_write_line("");
        console_write_line("+---------------- clockapp.texe (Clock & Timer 4.1.5) ----------------+");
        console_write("UTC/Local RTC: ");
        console_write_dec(dt.year); console_write("-");
        console_write_dec(dt.month); console_write("-");
        console_write_dec(dt.day); console_write(" ");
        console_write_dec(dt.hour); console_write(":");
        console_write_dec(dt.minute); console_write(":");
        console_write_dec(dt.second); console_write("  Uptime(ms)=");
        console_write_dec(clock::uptime_ms()); console_write_line("");
        console_write_line("  1 - Stopwatch (press any key to stop)   2 - Countdown Timer (sec)   0 - Exit");
        console_write("clock> ");
        char cmd[16]{}; console_read_line(cmd, sizeof(cmd));
        if (eq_ci(cmd, "0") || eq_ci(cmd, "q") || eq_ci(cmd, "exit")) return;

        if (eq_ci(cmd, "1")) {
            console_write_line("Stopwatch running... press any key to lap/stop.");
            const uint64_t t0 = arch::x86_64::uptime_ms_from_pit();
            char k = 0;
            while (!poll_key(k)) asm volatile("hlt");
            const uint64_t elapsed = arch::x86_64::uptime_ms_from_pit() - t0;
            console_write("Elapsed: "); console_write_dec(elapsed); console_write_line(" ms");
        } else if (eq_ci(cmd, "2")) {
            console_write("Seconds (1..60): ");
            char sbuf[16]{}; console_read_line(sbuf, sizeof(sbuf));
            uint64_t sec = parse_u64(sbuf, 3);
            if (sec > 60) sec = 60;
            while (sec > 0) {
                console_write("  "); console_write_dec(sec); console_write_line("...");
                delay_ms_pit(1000);
                --sec;
            }
            console_write_line("TIME UP!");
            (void)audio::play_tone(880, 180);
            (void)audio::play_tone(1047, 220);
        }
    }
}

// 8. games.texe - TristOS Arcade (Snake + Number Guess + Reaction Test via C11 PRNG)
void run_games_app() {
    uint64_t rng_state = arch::x86_64::uptime_ms_from_pit() ^ 0x4152434144454B45ULL;

    for (;;) {
        console_write_line("");
        console_write_line("+---------------- games.texe (TristOS 4.1.5 Arcade) ----------------+");
        console_write_line("  1 - Guess the Number (1..100)   2 - Grid Snake   3 - Reaction Test   0 - Exit");
        console_write("arcade> ");
        char sel[16]{}; console_read_line(sel, sizeof(sel));
        if (eq_ci(sel, "0") || eq_ci(sel, "q") || eq_ci(sel, "exit")) return;

        if (eq_ci(sel, "1")) {
            const uint64_t target = (trist_c_xorshift64(&rng_state) % 100ULL) + 1ULL;
            for (int tries = 1; tries <= 10; ++tries) {
                console_write("Guess #"); console_write_dec(static_cast<uint64_t>(tries)); console_write(": ");
                char gbuf[16]{}; console_read_line(gbuf, sizeof(gbuf));
                if (eq_ci(gbuf, "q")) break;
                const uint64_t g = parse_u64(gbuf, 0);
                if (g == target) {
                    console_write("Correct in "); console_write_dec(static_cast<uint64_t>(tries)); console_write_line(" tries!");
                    (void)audio::play_tone(784, 140);
                    break;
                }
                console_write_line(g < target ? "Too low!" : "Too high!");
            }
        } else if (eq_ci(sel, "2")) {
            static constexpr int GW = 16, GH = 8;
            int sx[32]{}, sy[32]{};
            int slen = 3, dx = 1, dy = 0, score = 0;
            for (int i = 0; i < slen; ++i) { sx[i] = 4 - i; sy[i] = 4; }
            int fx = static_cast<int>(trist_c_xorshift64(&rng_state) % GW);
            int fy = static_cast<int>(trist_c_xorshift64(&rng_state) % GH);

            console_write_line("Snake: type w/a/s/d per step (q quits). Eat '@'.");
            for (;;) {
                console_write_line("+----------------+");
                for (int r = 0; r < GH; ++r) {
                    console_write("|");
                    for (int c = 0; c < GW; ++c) {
                        char ch = ' ';
                        if (c == fx && r == fy) ch = '@';
                        for (int s = 0; s < slen; ++s) {
                            if (sx[s] == c && sy[s] == r) { ch = (s == 0) ? 'O' : 'o'; break; }
                        }
                        char o[2] = {ch, '\0'}; console_write(o);
                    }
                    console_write_line("|");
                }
                console_write_line("+----------------+");
                console_write("Score="); console_write_dec(static_cast<uint64_t>(score)); console_write(" [w/a/s/d/q]> ");
                char step[16]{}; console_read_line(step, sizeof(step));
                if (eq_ci(step, "q")) break;
                if (step[0] == 'w') { dx = 0; dy = -1; }
                else if (step[0] == 's') { dx = 0; dy = 1; }
                else if (step[0] == 'a') { dx = -1; dy = 0; }
                else if (step[0] == 'd') { dx = 1; dy = 0; }

                const int nx = sx[0] + dx;
                const int ny = sy[0] + dy;
                if (nx < 0 || nx >= GW || ny < 0 || ny >= GH) {
                    console_write_line("Crashed into wall! Game Over.");
                    break;
                }
                for (int i = slen - 1; i > 0; --i) { sx[i] = sx[i - 1]; sy[i] = sy[i - 1]; }
                sx[0] = nx; sy[0] = ny;
                if (nx == fx && ny == fy) {
                    ++score;
                    if (slen < 30) { sx[slen] = sx[slen - 1]; sy[slen] = sy[slen - 1]; ++slen; }
                    fx = static_cast<int>(trist_c_xorshift64(&rng_state) % GW);
                    fy = static_cast<int>(trist_c_xorshift64(&rng_state) % GH);
                }
            }
        } else if (eq_ci(sel, "3")) {
            const uint32_t wait_ms = 600u + static_cast<uint32_t>(trist_c_xorshift64(&rng_state) % 1500ULL);
            console_write_line("Get ready...");
            delay_ms_pit(wait_ms);
            console_write_line("PRESS ANY KEY NOW!");
            (void)audio::play_tone(880, 60);
            const uint64_t t0 = arch::x86_64::uptime_ms_from_pit();
            char k = 0;
            while (!poll_key(k)) asm volatile("hlt");
            console_write("Reaction time: "); console_write_dec(arch::x86_64::uptime_ms_from_pit() - t0);
            console_write_line(" ms");
        }
    }
}

} // namespace trist::apps41
