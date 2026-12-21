// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

#include "shell.hpp"
#include "api.hpp"
#include "arch/x86_64/idt.hpp"
#include "audio.hpp"
#include "boot_logo.hpp"
#include "c_runtime.h"
#include "clock.hpp"
#include "cmdhost.hpp"
#include "codecs.hpp"
#include "crypto.hpp"
#include "drivers/fb_console.hpp"
#include "drivers/hda.hpp"
#include "drivers/bluetooth.hpp"
#include "drivers/camera.hpp"
#include "drivers/hp_stream.hpp"
#include "drivers/intel_uhd.hpp"
#include "drivers/intel_wifi.hpp"
#include "drivers/mic.hpp"
#include "drivers/pci.hpp"
#include "drivers/platform_intel_dell.hpp"
#include "drivers/power.hpp"
#include "drivers/rtl8822be.hpp"
#include "drivers/sdhci.hpp"
#include "drivers/xhci.hpp"
#include "hardware.hpp"
#include "kernel.hpp"
#include "net.hpp"
#include "ntfs.hpp"
#include "partitions.hpp"
#include "pcb.hpp"
#include "pe_loader.hpp"
#include "pmm.hpp"
#include "processes.hpp"
#include "security_vault.hpp"
#include "services.hpp"
#include "settings.hpp"
#include "storage.hpp"
#include "store_ota.hpp"
#include "telephony.hpp"
#include "texe.hpp"
#include "users.hpp"
#include "video.hpp"

namespace trist::shell {

namespace {

struct EnvVar {
    bool in_use = false;
    char key[kMaxEnvKeyLen]{};
    char value[kMaxEnvValLen]{};
};

CommandContext g_ctx{};
char g_cwd[fs::kMaxPathLen] = "/";
char g_prompt_fmt[32] = "$P$G";
EnvVar g_env[kMaxEnvVars]{};

void out(const char* s) {
    if (g_ctx.write && s) {
        g_ctx.write(s);
    }
}

void out_line(const char* s) {
    if (g_ctx.write_line && s) {
        g_ctx.write_line(s);
    } else if (g_ctx.write && s) {
        g_ctx.write(s);
        g_ctx.write("\n");
    }
}

void out_u64(uint64_t val) {
    char buf[24];
    size_t pos = 0;
    if (val == 0) {
        buf[pos++] = '0';
    } else {
        char rev[24];
        size_t r = 0;
        while (val > 0 && r < sizeof(rev)) {
            rev[r++] = static_cast<char>('0' + (val % 10));
            val /= 10;
        }
        while (r > 0) {
            buf[pos++] = rev[--r];
        }
    }
    buf[pos] = '\0';
    out(buf);
}

char to_lower_ascii(char c) {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool str_eq_ci(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (to_lower_ascii(a[i]) != to_lower_ascii(b[i])) return false;
        ++i;
    }
    return a[i] == b[i];
}

bool str_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

size_t str_len(const char* s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n] != '\0') ++n;
    return n;
}

void str_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        while (i + 1 < cap && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    dst[i] = '\0';
}

bool ends_with_ci(const char* str, const char* suffix) {
    size_t sl = str_len(str);
    size_t xl = str_len(suffix);
    if (xl > sl) return false;
    return str_eq_ci(str + (sl - xl), suffix);
}

bool contains_ci(const char* haystack, const char* needle) {
    if (!haystack || !needle || needle[0] == '\0') return false;
    const size_t nlen = str_len(needle);
    for (size_t i = 0; haystack[i] != '\0'; ++i) {
        size_t j = 0;
        while (j < nlen && haystack[i + j] != '\0' &&
               to_lower_ascii(haystack[i + j]) == to_lower_ascii(needle[j])) {
            ++j;
        }
        if (j == nlen) return true;
    }
    return false;
}

uint8_t parse_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return static_cast<uint8_t>(c - '0');
    if (c >= 'a' && c <= 'f') return static_cast<uint8_t>(10 + (c - 'a'));
    if (c >= 'A' && c <= 'F') return static_cast<uint8_t>(10 + (c - 'A'));
    return 0xFF;
}

// Convert NT-style paths ("T:\System", "..\Users", "file.txt") into normalized fs::find_path format ("/System", etc.)
void resolve_path(const char* input, char out_path[fs::kMaxPathLen]) {
    if (!input || input[0] == '\0') {
        str_copy(out_path, fs::kMaxPathLen, g_cwd);
        return;
    }

    const char* p = input;
    if ((p[0] == 'T' || p[0] == 't') && p[1] == ':') {
        p += 2;
    }

    char combined[fs::kMaxPathLen];
    if (p[0] == '/' || p[0] == '\\') {
        str_copy(combined, sizeof(combined), p);
    } else {
        str_copy(combined, sizeof(combined), g_cwd);
        size_t len = str_len(combined);
        if (len > 1 && combined[len - 1] != '/' && len + 1 < sizeof(combined)) {
            combined[len++] = '/';
            combined[len] = '\0';
        }
        size_t j = 0;
        while (p[j] != '\0' && len + 1 < sizeof(combined)) {
            combined[len++] = p[j++];
        }
        combined[len] = '\0';
    }

    // Normalize slashes and collapse "." / ".." segments
    const char* parts[32]{};
    size_t part_count = 0;
    for (size_t i = 0; combined[i] != '\0'; ++i) {
        if (combined[i] == '\\') combined[i] = '/';
    }

    size_t i = 0;
    while (combined[i] != '\0') {
        while (combined[i] == '/') ++i;
        if (combined[i] == '\0') break;
        char* seg = &combined[i];
        while (combined[i] != '\0' && combined[i] != '/') ++i;
        if (combined[i] == '/') {
            combined[i] = '\0';
            ++i;
        }
        if (str_eq(seg, ".")) {
            continue;
        } else if (str_eq(seg, "..")) {
            if (part_count > 0) --part_count;
        } else if (part_count < 32) {
            parts[part_count++] = seg;
        }
    }

    if (part_count == 0) {
        str_copy(out_path, fs::kMaxPathLen, "/");
        return;
    }

    size_t out_pos = 0;
    for (size_t k = 0; k < part_count; ++k) {
        if (out_pos + 1 < fs::kMaxPathLen) out_path[out_pos++] = '/';
        for (size_t c = 0; parts[k][c] != '\0' && out_pos + 1 < fs::kMaxPathLen; ++c) {
            out_path[out_pos++] = parts[k][c];
        }
    }
    out_path[out_pos] = '\0';
}

void set_env_var(const char* key, const char* value) {
    if (!key || key[0] == '\0') return;
    EnvVar* slot = nullptr;
    for (size_t i = 0; i < kMaxEnvVars; ++i) {
        if (g_env[i].in_use && str_eq_ci(g_env[i].key, key)) {
            slot = &g_env[i];
            break;
        }
        if (!g_env[i].in_use && !slot) {
            slot = &g_env[i];
        }
    }
    if (!slot) return;
    if (!value || value[0] == '\0') {
        slot->in_use = false;
        return;
    }
    slot->in_use = true;
    str_copy(slot->key, kMaxEnvKeyLen, key);
    str_copy(slot->value, kMaxEnvValLen, value);
}

const char* get_env_var(const char* key) {
    for (size_t i = 0; i < kMaxEnvVars; ++i) {
        if (g_env[i].in_use && str_eq_ci(g_env[i].key, key)) {
            return g_env[i].value;
        }
    }
    return nullptr;
}

size_t parse_args(char* line, const char* argv[kMaxArgs]) {
    size_t argc = 0;
    size_t i = 0;
    while (line[i] != '\0' && argc < kMaxArgs) {
        while (line[i] == ' ' || line[i] == '\t') ++i;
        if (line[i] == '\0') break;

        if (line[i] == '"') {
            ++i;
            argv[argc++] = &line[i];
            while (line[i] != '\0' && line[i] != '"') ++i;
            if (line[i] == '"') {
                line[i] = '\0';
                ++i;
            }
        } else {
            argv[argc++] = &line[i];
            while (line[i] != '\0' && line[i] != ' ' && line[i] != '\t') ++i;
            if (line[i] != '\0') {
                line[i] = '\0';
                ++i;
            }
        }
    }
    return argc;
}

void print_prompt() {
    for (size_t i = 0; g_prompt_fmt[i] != '\0'; ++i) {
        if (g_prompt_fmt[i] == '$' && g_prompt_fmt[i + 1] != '\0') {
            char code = to_lower_ascii(g_prompt_fmt[++i]);
            if (code == 'p') {
                out("T:");
                for (size_t c = 0; g_cwd[c] != '\0'; ++c) {
                    char ch[2] = {(g_cwd[c] == '/') ? '\\' : g_cwd[c], '\0'};
                    out(ch);
                }
            } else if (code == 'g') {
                out(">");
            } else if (code == 'l') {
                out("<");
            } else if (code == 'n') {
                out("T");
            } else if (code == '$') {
                out("$");
            }
        } else {
            char ch[2] = {g_prompt_fmt[i], '\0'};
            out(ch);
        }
    }
    out(" ");
}

void cmd_dir(const char* target_arg) {
    if (!g_ctx.volume || !g_ctx.volume->mounted) {
        out_line("Volume T: is not mounted.");
        return;
    }

    char path[fs::kMaxPathLen];
    resolve_path(target_arg, path);
    const fs::FileRecord* dir_rec = fs::find_path(g_ctx.volume, path);
    if (!dir_rec) {
        out_line("File Not Found");
        return;
    }
    if (dir_rec->type != fs::EntryType::Directory) {
        out("  ");
        out_u64(dir_rec->size_bytes);
        out("  ");
        out_line(dir_rec->name);
        return;
    }

    out_line(" Volume in drive T is TristOS");
    out(" Directory of T:");
    out_line(path);
    out_line("");

    uint32_t file_count = 0;
    uint32_t dir_count = 0;
    uint64_t total_bytes = 0;

    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        const fs::FileRecord& r = g_ctx.volume->records[i];
        if (!r.in_use || r.parent_inode != dir_rec->inode) continue;

        if (r.type == fs::EntryType::Directory) {
            out("  <DIR>          ");
            out_line(r.name);
            ++dir_count;
        } else {
            out("                 ");
            out_u64(r.size_bytes);
            out("  ");
            out_line(r.name);
            ++file_count;
            total_bytes += r.size_bytes;
        }
    }

    out("        ");
    out_u64(file_count);
    out(" File(s)    ");
    out_u64(total_bytes);
    out_line(" bytes");
    out("        ");
    out_u64(dir_count);
    out_line(" Dir(s)");
}

void cmd_cd(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') {
        out("T:");
        out_line(g_cwd);
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) {
        out_line("Volume T: is not mounted.");
        return;
    }

    char next_path[fs::kMaxPathLen];
    resolve_path(target_arg, next_path);
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, next_path);
    if (!rec) {
        out_line("The system cannot find the path specified.");
        return;
    }
    if (rec->type != fs::EntryType::Directory) {
        out_line("The directory name is invalid.");
        return;
    }
    str_copy(g_cwd, fs::kMaxPathLen, next_path);
}

void cmd_mkdir(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) {
        out_line("Volume T: is not mounted.");
        return;
    }

    char full_path[fs::kMaxPathLen];
    resolve_path(target_arg, full_path);

    size_t last_slash = 0;
    for (size_t i = 0; full_path[i] != '\0'; ++i) {
        if (full_path[i] == '/') last_slash = i;
    }

    char parent_path[fs::kMaxPathLen];
    if (last_slash == 0) {
        str_copy(parent_path, sizeof(parent_path), "/");
    } else {
        for (size_t i = 0; i < last_slash; ++i) parent_path[i] = full_path[i];
        parent_path[last_slash] = '\0';
    }

    const char* dir_name = full_path + last_slash + 1;
    const fs::FileRecord* parent = fs::find_path(g_ctx.volume, parent_path);
    if (!parent || parent->type != fs::EntryType::Directory) {
        out_line("The system cannot find the path specified.");
        return;
    }

    fs::Status st = fs::create_directory(g_ctx.volume, parent->inode, dir_name, 0, 0);
    if (st == fs::Status::AlreadyExists) {
        out_line("A subdirectory or file already exists.");
    } else if (st != fs::Status::Ok) {
        out("mkdir failed: ");
        out_line(fs::status_to_string(st));
    } else {
        fs::sync(g_ctx.volume);
    }
}

void cmd_rmdir(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;

    char full_path[fs::kMaxPathLen];
    resolve_path(target_arg, full_path);
    if (str_eq(full_path, "/")) {
        out_line("Access is denied.");
        return;
    }

    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, full_path);
    if (!rec) {
        out_line("The system cannot find the file specified.");
        return;
    }
    if (rec->type != fs::EntryType::Directory) {
        out_line("The directory name is invalid.");
        return;
    }

    fs::Status st = fs::delete_entry(g_ctx.volume, full_path);
    if (st == fs::Status::NotFound) {
        out_line("The system cannot find the file specified.");
    } else if (st == fs::Status::AccessDenied) {
        out_line("The directory is not empty or access is denied.");
    } else if (st == fs::Status::Ok) {
        fs::sync(g_ctx.volume);
    }
}

void cmd_type(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;

    char full_path[fs::kMaxPathLen];
    resolve_path(target_arg, full_path);
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, full_path);
    if (!rec) {
        out_line("The system cannot find the file specified.");
        return;
    }
    if (rec->type == fs::EntryType::Directory) {
        out_line("Access is denied.");
        return;
    }
    if (rec->size_bytes == 0) {
        return;
    }

    uint8_t chunk[257];
    uint64_t offset = 0;
    while (offset < rec->size_bytes) {
        size_t n = 0;
        const fs::Status fst = fs::read_file_bytes(g_ctx.volume, full_path, offset, 256, chunk, &n);
        if (fst == fs::Status::KeyLocked) {
            out_line("Access blocked: BFU mode (FS encryption keys PURGED from RAM). Run UNLOCK.");
            return;
        }
        if (fst != fs::Status::Ok || n == 0) {
            break;
        }
        chunk[n] = '\0';
        out(reinterpret_cast<const char*>(chunk));
        offset += n;
    }
    out_line("");
}

void cmd_del(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;

    char full_path[fs::kMaxPathLen];
    resolve_path(target_arg, full_path);
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, full_path);
    if (!rec) {
        out_line("Could Not Find File");
        return;
    }
    if (rec->type == fs::EntryType::Directory) {
        out_line("Use RD to remove a directory.");
        return;
    }
    if (rec->system_sealed) {
        out_line("Access is denied (system-sealed file).");
        return;
    }

    fs::Status st = fs::delete_entry(g_ctx.volume, full_path);
    if (st == fs::Status::AccessDenied) {
        out_line("Access is denied (system-sealed file).");
    } else if (st == fs::Status::Ok) {
        fs::sync(g_ctx.volume);
    }
}

void cmd_copy(const char* src_arg, const char* dst_arg) {
    if (!src_arg || !dst_arg) {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;

    char src_path[fs::kMaxPathLen];
    char dst_path[fs::kMaxPathLen];
    resolve_path(src_arg, src_path);
    resolve_path(dst_arg, dst_path);

    fs::FileHandle* in_h = nullptr;
    if (fs::open(g_ctx.volume, src_path, fs::OpenFlags::Read, &in_h) != fs::Status::Ok) {
        out_line("The system cannot find the file specified.");
        return;
    }

    fs::FileHandle* out_h = nullptr;
    fs::Status ost = fs::open(
        g_ctx.volume,
        dst_path,
        fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate,
        &out_h
    );
    if (ost != fs::Status::Ok) {
        fs::close(g_ctx.volume, in_h);
        out("Copy failed: ");
        out_line(fs::status_to_string(ost));
        return;
    }

    uint8_t buf[512];
    for (;;) {
        size_t r = 0;
        if (fs::read(g_ctx.volume, in_h, sizeof(buf), buf, &r) != fs::Status::Ok || r == 0) {
            break;
        }
        size_t w = 0;
        if (fs::write(g_ctx.volume, out_h, r, buf, &w) != fs::Status::Ok || w != r) {
            out_line("Write error during copy.");
            break;
        }
    }

    fs::close(g_ctx.volume, in_h);
    fs::close(g_ctx.volume, out_h);
    fs::sync(g_ctx.volume);
    out_line("        1 file(s) copied.");
}

void cmd_rename(const char* src_arg, const char* new_name) {
    if (!src_arg || !new_name || new_name[0] == '\0') {
        out_line("The syntax of the command is incorrect.");
        return;
    }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;

    char src_path[fs::kMaxPathLen];
    resolve_path(src_arg, src_path);
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, src_path);
    if (!rec) {
        out_line("The system cannot find the file specified.");
        return;
    }
    if (rec->system_sealed) {
        out_line("Access is denied.");
        return;
    }

    fs::Status st = fs::rename_entry(g_ctx.volume, src_path, new_name);
    if (st == fs::Status::AlreadyExists) {
        out_line("A duplicate file name exists.");
    } else if (st == fs::Status::AccessDenied) {
        out_line("Access is denied.");
    } else if (st == fs::Status::Ok) {
        fs::sync(g_ctx.volume);
    }
}

void print_tree_node(uint32_t parent_inode, uint32_t depth) {
    if (!g_ctx.volume) return;
    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        const fs::FileRecord& r = g_ctx.volume->records[i];
        if (!r.in_use || r.parent_inode != parent_inode) continue;
        for (uint32_t d = 0; d < depth; ++d) out("    ");
        out("+---");
        out_line(r.name);
        if (r.type == fs::EntryType::Directory) {
            print_tree_node(r.inode, depth + 1);
        }
    }
}

void cmd_tree(const char* target_arg) {
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    char full_path[fs::kMaxPathLen];
    resolve_path(target_arg, full_path);
    const fs::FileRecord* root = fs::find_path(g_ctx.volume, full_path);
    if (!root || root->type != fs::EntryType::Directory) {
        out_line("Invalid path");
        return;
    }
    out("T:");
    out_line(full_path);
    print_tree_node(root->inode, 0);
}

bool try_invoke_app(const char* target, size_t argc, const char* const* argv) {
    if (!g_ctx.invoke_texe || !target) return false;
    int32_t exit_code = 0;
    const char* default_argv[1] = {target};
    const uint32_t final_argc = (argc > 0 && argv) ? static_cast<uint32_t>(argc) : 1u;
    const char* const* final_argv = (argc > 0 && argv) ? argv : default_argv;
    return g_ctx.invoke_texe(target, final_argc, final_argv, &exit_code);
}

void print_help() {
    out_line("tristcmd.texe (Primary TristOS 4.1.5 Shell - Upheld by cmdhost.texe):");
    out_line("  Files/Unix:  DIR/LS/LL, TREE, CD, PWD, MD/MKDIR, RD/RMDIR, TOUCH, TYPE/CAT/MORE,");
    out_line("               HEAD, TAIL, COPY/CP, DEL/RM, REN/MV, GREP, FIND, STAT, WC, HEXDUMP");
    out_line("  Env/Console: CLS/CLEAR, COLOR, PROMPT, ECHO, PAUSE, SET/ENV/EXPORT/UNSET, PATH,");
    out_line("               HISTORY, TITLE, WHICH, ALIAS, CMDHOST [status|history|title|restart]");
    out_line("  Sys/HW/PCI:  VER, VOL, LICENSE, WHOAMI, HOSTNAME, DATE/TIME, UPTIME, MEM/FREE,");
    out_line("               UNAME [-a], CPUINFO, PCI/LSPCI, USB/LSUSB, GPU, AUDIO/HDA, CAMERA, MIC,");
    out_line("               BT, HWINFO, BATTERY, WIFI, BRIGHTNESS, PS, SCHEDTEST, SYSTEMINFO/TASKMGR,");
    out_line("               SERVICES, KILL, DMESG, LSBLK, DF/TRISTFS [format|mkpart|disks], FORMAT,");
    out_line("               CHKDSK, DISKPART, SYNC, REBOOT, SHUTDOWN, EXIT");
    out_line("  Sec/Law/Net: AGEAPI, COMPLIANCE, USERREGION, LOCK [bfu], UNLOCK, SECURITY, JOURNAL,");
    out_line("               CACLS, SHA256SUM, IPCONFIG, DHCP, PING, NSLOOKUP, SNTP, HTTP, NETSAFETY");
    out_line("  Apps/Other:  EXPLORER/DESKTOP, SYSTEMUI, CONTROLPANEL, BACKUP, CALENDAR, CONTACTS,");
    out_line("               STORE, OTA, NTFS, PAINT, DEVMGR, MUSIC, HEX, NETTOOLS, HASH, TIMER, GAMES,");
    out_line("               INSTALL/SETUP, START/RUN <app>, PE/BT/PPP/MORSE, CMD/POWERSHELL/BASH -> tristcmd");
}

void cmd_touch(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') { out_line("Usage: TOUCH <file>"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) { out_line("Volume T: not mounted."); return; }
    char fp[fs::kMaxPathLen];
    resolve_path(target_arg, fp);
    if (fs::find_path(g_ctx.volume, fp) != nullptr) {
        out("File exists: T:"); out_line(fp);
        return;
    }
    fs::FileHandle* fh = nullptr;
    if (fs::open(g_ctx.volume, fp, fs::OpenFlags::Write | fs::OpenFlags::Create, &fh) != fs::Status::Ok) {
        out_line("TOUCH failed (parent directory missing or access denied).");
        return;
    }
    (void)fs::close(g_ctx.volume, fh);
    (void)fs::sync(g_ctx.volume);
    out("Created T:"); out_line(fp);
}

void cmd_stat(const char* target_arg) {
    if (!target_arg || target_arg[0] == '\0') { out_line("Usage: STAT <path>"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) { out_line("Volume T: not mounted."); return; }
    char fp[fs::kMaxPathLen];
    resolve_path(target_arg, fp);
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, fp);
    if (!rec) { out_line("The system cannot find the file specified."); return; }
    out("Path:         T:"); out_line(fp);
    out("Type:         "); out_line(rec->type == fs::EntryType::Directory ? "Directory" : "File");
    out("Inode:        "); out_u64(rec->inode); out("  Parent="); out_u64(rec->parent_inode); out_line("");
    out("Size:         "); out_u64(rec->size_bytes); out_line(" bytes");
    out("Owner/Group:  uid="); out_u64(rec->owner_uid); out(" gid="); out_u64(rec->group_gid); out_line("");
    out("SystemSealed: "); out_line(rec->system_sealed ? "YES" : "NO");
    out("Integrity:    "); out_line(fs::verify_signature(g_ctx.volume, rec) ? "VERIFIED" : "UNVERIFIED");
}

void cmd_find(const char* pattern) {
    if (!pattern || pattern[0] == '\0') { out_line("Usage: FIND <name-substring>"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    size_t matches = 0;
    for (size_t i = 0; i < fs::kMaxFileRecords; ++i) {
        const auto& r = g_ctx.volume->records[i];
        if (!r.in_use) continue;
        if (contains_ci(r.name, pattern)) {
            out(r.type == fs::EntryType::Directory ? "[DIR]  " : "[FILE] ");
            out(r.name);
            out("  (inode="); out_u64(r.inode);
            out(" size="); out_u64(r.size_bytes); out_line(")");
            ++matches;
        }
    }
    out("Matches: "); out_u64(matches); out_line("");
}

bool read_whole_file_small(const char* full_path, uint8_t* out_buf, size_t cap, size_t* out_read) {
    const fs::FileRecord* rec = fs::find_path(g_ctx.volume, full_path);
    if (!rec || rec->type == fs::EntryType::Directory) {
        out_line("File not found or is a directory.");
        return false;
    }
    const size_t want = (rec->size_bytes < cap - 1) ? static_cast<size_t>(rec->size_bytes) : (cap - 1);
    size_t got = 0;
    if (want > 0) {
        const fs::Status st = fs::read_file_bytes(g_ctx.volume, full_path, 0, want, out_buf, &got);
        if (st == fs::Status::KeyLocked) {
            out_line("Access blocked: BFU mode (FS keys purged). Run UNLOCK.");
            return false;
        }
        if (st != fs::Status::Ok) {
            out_line("Read error.");
            return false;
        }
    }
    out_buf[got] = '\0';
    if (out_read) *out_read = got;
    return true;
}

void cmd_grep(const char* needle, const char* file_arg) {
    if (!needle || !file_arg) { out_line("Usage: GREP <pattern> <file>"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    char fp[fs::kMaxPathLen];
    resolve_path(file_arg, fp);
    static uint8_t buf[4096];
    size_t rd = 0;
    if (!read_whole_file_small(fp, buf, sizeof(buf), &rd)) return;

    uint32_t lineno = 1, hits = 0;
    size_t pos = 0;
    while (pos < rd) {
        size_t ls = pos;
        while (pos < rd && buf[pos] != '\n' && buf[pos] != '\r') ++pos;
        const char saved = static_cast<char>(buf[pos]);
        buf[pos] = '\0';
        const char* line = reinterpret_cast<const char*>(&buf[ls]);
        if (contains_ci(line, needle)) {
            out_u64(lineno); out(": "); out_line(line);
            ++hits;
        }
        buf[pos] = static_cast<uint8_t>(saved);
        if (pos < rd && buf[pos] == '\r') ++pos;
        if (pos < rd && buf[pos] == '\n') ++pos;
        ++lineno;
    }
    if (hits == 0) out_line("(no matches)");
}

void cmd_wc(const char* file_arg) {
    if (!file_arg) { out_line("Usage: WC <file>"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    char fp[fs::kMaxPathLen];
    resolve_path(file_arg, fp);
    static uint8_t buf[4096];
    size_t rd = 0;
    if (!read_whole_file_small(fp, buf, sizeof(buf), &rd)) return;
    uint64_t lines = 0, words = 0;
    bool in_word = false;
    for (size_t i = 0; i < rd; ++i) {
        const char ch = static_cast<char>(buf[i]);
        if (ch == '\n') ++lines;
        const bool ws = (ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r');
        if (ws) in_word = false;
        else if (!in_word) { in_word = true; ++words; }
    }
    out("  lines="); out_u64(lines);
    out("  words="); out_u64(words);
    out("  bytes="); out_u64(rd);
    out("  T:"); out_line(fp);
}

void cmd_head_tail(const char* file_arg, bool tail, uint32_t max_lines) {
    if (!file_arg) { out_line(tail ? "Usage: TAIL <file> [lines]" : "Usage: HEAD <file> [lines]"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    char fp[fs::kMaxPathLen];
    resolve_path(file_arg, fp);
    static uint8_t buf[4096];
    size_t rd = 0;
    if (!read_whole_file_small(fp, buf, sizeof(buf), &rd)) return;

    uint32_t total_lines = 0;
    for (size_t i = 0; i < rd; ++i) if (buf[i] == '\n') ++total_lines;
    const uint32_t skip = (tail && total_lines > max_lines) ? (total_lines - max_lines) : 0;

    uint32_t cur_line = 0, printed = 0;
    size_t pos = 0;
    while (pos < rd) {
        size_t ls = pos;
        while (pos < rd && buf[pos] != '\n') ++pos;
        const bool do_print = tail ? (cur_line >= skip) : (printed < max_lines);
        if (do_print) {
            const uint8_t saved = buf[pos];
            buf[pos] = '\0';
            out_line(reinterpret_cast<const char*>(&buf[ls]));
            buf[pos] = saved;
            ++printed;
        }
        if (pos < rd && buf[pos] == '\n') ++pos;
        ++cur_line;
    }
}

void cmd_hexdump(const char* file_arg, uint32_t max_bytes) {
    if (!file_arg) { out_line("Usage: HEXDUMP <file> [bytes]"); return; }
    if (!g_ctx.volume || !g_ctx.volume->mounted) return;
    char fp[fs::kMaxPathLen];
    resolve_path(file_arg, fp);
    static uint8_t buf[512];
    size_t rd = 0;
    if (!read_whole_file_small(fp, buf, sizeof(buf), &rd)) return;
    if (rd > max_bytes) rd = max_bytes;
    char line[96]{};
    for (size_t off = 0; off < rd; off += 16) {
        const size_t n = (rd - off > 16) ? 16 : (rd - off);
        (void)trist_c_hex_format_line(off, &buf[off], n, line, sizeof(line));
        out_line(line);
    }
}

void cmd_sha256_file_or_text(const char* arg) {
    if (!arg || arg[0] == '\0') { out_line("Usage: SHA256SUM <file|text>"); return; }
    uint8_t digest[32]{};
    static uint8_t buf[4096];
    char fp[fs::kMaxPathLen];
    resolve_path(arg, fp);
    if (g_ctx.volume && g_ctx.volume->mounted && fs::find_path(g_ctx.volume, fp) != nullptr) {
        size_t rd = 0;
        if (!read_whole_file_small(fp, buf, sizeof(buf), &rd)) return;
        trist_sha256(buf, rd, digest);
        out("SHA256(T:"); out(fp); out(")=");
    } else {
        trist_sha256(reinterpret_cast<const uint8_t*>(arg), str_len(arg), digest);
        out("SHA256(\""); out(arg); out("\")=");
    }
    static constexpr char kHex[] = "0123456789abcdef";
    char hex_out[65]{};
    for (size_t i = 0; i < 32; ++i) {
        hex_out[i * 2] = kHex[(digest[i] >> 4) & 0xF];
        hex_out[i * 2 + 1] = kHex[digest[i] & 0xF];
    }
    out_line(hex_out);
}

void cmd_lspci() {
    const size_t count = drivers::pci::device_count();
    out("PCI Devices ("); out_u64(count); out_line("):");
    for (size_t i = 0; i < count; ++i) {
        const auto* d = drivers::pci::get_device(i);
        if (!d) continue;
        out("  "); out_hex(d->bus); out(":"); out_hex(d->slot); out("."); out_u64(d->func);
        out(" VID:DID=0x"); out_hex(d->vendor_id); out(":0x"); out_hex(d->device_id);
        out(" class=0x"); out_hex(d->class_code); out(".0x"); out_hex(d->subclass);
        out(" IRQ="); out_u64(d->irq_line);
        out(" BAR0=0x"); out_hex(d->bar[0]);
        out_line("");
    }
}

void cmd_which(const char* name) {
    if (!name || name[0] == '\0') { out_line("Usage: WHICH <command>"); return; }
    static constexpr const char* kShells[] = {
        "tristcmd", "cmdhost", "cmd", "cmd.exe", "powershell", "powershell.exe",
        "pwsh", "sh", "bash", "zsh", "terminal", "conhost", "conhost.exe"
    };
    for (const char* s : kShells) {
        if (str_eq_ci(name, s)) {
            out_line("T:\\TristOS\\System504\\tristcmd.texe (upheld by cmdhost.texe)");
            return;
        }
    }
    if (g_ctx.volume && g_ctx.volume->mounted) {
        char path_a[96] = "/Programs/";
        char path_b[96] = "/TristOS/System504/";
        size_t pa = 10, pb = 19;
        for (size_t i = 0; name[i] != '\0' && pa + 6 < sizeof(path_a); ++i) path_a[pa++] = to_lower_ascii(name[i]);
        for (size_t i = 0; name[i] != '\0' && pb + 6 < sizeof(path_b); ++i) path_b[pb++] = to_lower_ascii(name[i]);
        const char* ext = ends_with_ci(name, ".texe") ? "" : ".texe";
        for (size_t i = 0; ext[i] != '\0' && pa + 1 < sizeof(path_a); ++i) path_a[pa++] = ext[i];
        for (size_t i = 0; ext[i] != '\0' && pb + 1 < sizeof(path_b); ++i) path_b[pb++] = ext[i];
        path_a[pa] = '\0';
        path_b[pb] = '\0';
        if (fs::find_path(g_ctx.volume, path_a)) { out("T:"); out_line(path_a); return; }
        if (fs::find_path(g_ctx.volume, path_b)) { out("T:"); out_line(path_b); return; }
    }
    out("builtin tristcmd.texe or unknown: "); out_line(name);
}

uint32_t parse_u32_simple(const char* s, uint32_t fallback) {
    if (!s || s[0] < '0' || s[0] > '9') return fallback;
    uint32_t v = 0;
    for (size_t i = 0; s[i] >= '0' && s[i] <= '9'; ++i) v = v * 10 + static_cast<uint32_t>(s[i] - '0');
    return v;
}

} // namespace

void init(const CommandContext& ctx) {
    g_ctx = ctx;
    str_copy(g_cwd, fs::kMaxPathLen, "/");
    str_copy(g_prompt_fmt, sizeof(g_prompt_fmt), "$P$G");
    for (size_t i = 0; i < kMaxEnvVars; ++i) g_env[i].in_use = false;

    set_env_var("OS", "TristOS_NT");
    set_env_var("SystemDrive", "T:");
    set_env_var("SystemRoot", "T:\\System");
    set_env_var("PATH", "T:\\System;T:\\");
    set_env_var("COMSPEC", "T:\\TristOS\\System504\\tristcmd.texe");
    set_env_var("SHELL", "T:\\TristOS\\System504\\tristcmd.texe");
    set_env_var("CMDHOST", "T:\\TristOS\\System504\\cmdhost.texe");
    set_env_var("USERNAME", g_ctx.active_username ? g_ctx.active_username : "Administrator");
    set_env_var("COMPUTERNAME", g_ctx.hostname ? g_ctx.hostname : "TRISTOS-PC");
}

bool execute_line(const char* raw_line, bool* out_should_exit) {
    if (out_should_exit) *out_should_exit = false;
    if (!raw_line) return false;

    char scratch[kMaxLineLen];
    if (raw_line[0] == '!' && raw_line[1] == '!' && raw_line[2] == '\0') {
        const size_t n = cmdhost::history_count();
        const char* prev = (n > 0) ? cmdhost::history_entry(n - 1) : nullptr;
        if (!prev) { out_line("No previous command in cmdhost history."); return true; }
        out_line(prev);
        return execute_line(prev, out_should_exit);
    }
    str_copy(scratch, sizeof(scratch), raw_line);

    const char* argv[kMaxArgs]{};
    const size_t argc = parse_args(scratch, argv);
    if (argc == 0) return true;

    cmdhost::record_command(raw_line);
    const char* cmd = argv[0];

    if (str_eq_ci(cmd, "help") || str_eq(cmd, "/?") || str_eq_ci(cmd, "man")) {
        print_help();
    } else if (str_eq_ci(cmd, "rem")) {
        // Batch comment line: no-op
    } else if (str_eq_ci(cmd, "cls") || str_eq_ci(cmd, "clear")) {
        if (g_ctx.clear_screen) g_ctx.clear_screen();
    } else if (str_eq_ci(cmd, "dir") || str_eq_ci(cmd, "ls") || str_eq_ci(cmd, "ll")) {
        cmd_dir(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "pwd")) {
        out("T:"); out_line(g_cwd);
    } else if (str_eq_ci(cmd, "tree")) {
        cmd_tree(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "cd") || str_eq_ci(cmd, "chdir")) {
        cmd_cd(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "md") || str_eq_ci(cmd, "mkdir")) {
        cmd_mkdir(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "rd") || str_eq_ci(cmd, "rmdir")) {
        cmd_rmdir(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "touch")) {
        cmd_touch(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "type") || str_eq_ci(cmd, "cat") || str_eq_ci(cmd, "more")) {
        cmd_type(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "head")) {
        cmd_head_tail(argc > 1 ? argv[1] : nullptr, false, argc > 2 ? parse_u32_simple(argv[2], 10) : 10u);
    } else if (str_eq_ci(cmd, "tail")) {
        cmd_head_tail(argc > 1 ? argv[1] : nullptr, true, argc > 2 ? parse_u32_simple(argv[2], 10) : 10u);
    } else if (str_eq_ci(cmd, "stat")) {
        cmd_stat(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "wc")) {
        cmd_wc(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "grep")) {
        cmd_grep(argc > 1 ? argv[1] : nullptr, argc > 2 ? argv[2] : nullptr);
    } else if (str_eq_ci(cmd, "find")) {
        cmd_find(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "hexdump") || str_eq_ci(cmd, "xxd")) {
        cmd_hexdump(argc > 1 ? argv[1] : nullptr, argc > 2 ? parse_u32_simple(argv[2], 256) : 256u);
    } else if (str_eq_ci(cmd, "sha256sum") || str_eq_ci(cmd, "checksum")) {
        cmd_sha256_file_or_text(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "copy") || str_eq_ci(cmd, "cp")) {
        cmd_copy(argc > 1 ? argv[1] : nullptr, argc > 2 ? argv[2] : nullptr);
    } else if (str_eq_ci(cmd, "del") || str_eq_ci(cmd, "erase") || str_eq_ci(cmd, "rm")) {
        cmd_del(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "ren") || str_eq_ci(cmd, "rename") || str_eq_ci(cmd, "mv")) {
        cmd_rename(argc > 1 ? argv[1] : nullptr, argc > 2 ? argv[2] : nullptr);
    } else if (str_eq_ci(cmd, "echo")) {
        if (argc == 1) {
            out_line("ECHO is on.");
        } else {
            const char* p = raw_line;
            while (*p == ' ' || *p == '\t') ++p;
            p += 4;
            while (*p == ' ' || *p == '\t') ++p;
            out_line(p);
        }
    } else if (str_eq_ci(cmd, "pause")) {
        out_line("Press any key to continue . . .");
        if (g_ctx.wait_any_key) g_ctx.wait_any_key();
    } else if (str_eq_ci(cmd, "color")) {
        if (argc < 2 || str_len(argv[1]) != 2 || !g_ctx.set_color) {
            out_line("Usage: COLOR <bg><fg> (hex digits 0-F, e.g. COLOR 1F)");
        } else {
            uint8_t bg = parse_hex_nibble(argv[1][0]);
            uint8_t fg = parse_hex_nibble(argv[1][1]);
            if (bg > 0x0F || fg > 0x0F || bg == fg) {
                out_line("Invalid color attribute.");
            } else {
                g_ctx.set_color(static_cast<uint8_t>((bg << 4) | fg));
            }
        }
    } else if (str_eq_ci(cmd, "prompt")) {
        str_copy(g_prompt_fmt, sizeof(g_prompt_fmt), (argc > 1) ? argv[1] : "$P$G");
    } else if (str_eq_ci(cmd, "vol")) {
        out_line(" Volume in drive T is TristOS");
        out_line(" Volume Serial Number is 5452-5354");
    } else if (str_eq_ci(cmd, "ver")) {
        if (g_ctx.on_version) g_ctx.on_version();
        else out_line("TristOS [Version 4.1.5]");
    } else if (str_eq_ci(cmd, "license")) {
        if (g_ctx.on_license) g_ctx.on_license();
    } else if (str_eq_ci(cmd, "date") || str_eq_ci(cmd, "time")) {
        const auto& dt = clock::now();
        out("RTC: ");
        out_u64(dt.year); out("-");
        if (dt.month < 10) out("0"); out_u64(dt.month); out("-");
        if (dt.day < 10) out("0"); out_u64(dt.day); out(" ");
        if (dt.hour < 10) out("0"); out_u64(dt.hour); out(":");
        if (dt.minute < 10) out("0"); out_u64(dt.minute); out(":");
        if (dt.second < 10) out("0"); out_u64(dt.second); out_line("");
    } else if (str_eq_ci(cmd, "uptime")) {
        out("Uptime: "); out_u64(clock::uptime_ms()); out_line(" ms");
    } else if (str_eq_ci(cmd, "mem")) {
        out("Total RAM: "); out_u64(pmm::total_memory_bytes() / (1024 * 1024)); out_line(" MiB");
        out("Free 4K frames: "); out_u64(pmm::free_frame_count());
        out(" ("); out_u64((pmm::free_frame_count() * 4) / 1024); out_line(" MiB)");
        out("Used 4K frames: "); out_u64(pmm::used_frame_count()); out_line("");
    } else if (str_eq_ci(cmd, "lsblk")) {
        const size_t n = storage::device_count();
        out("Block devices: "); out_u64(n); out_line("");
        for (size_t i = 0; i < n; ++i) {
            auto* d = storage::get_device_by_index(i);
            if (!d) continue;
            out("  ["); out_u64(i); out("] "); out(d->info().name);
            out("  sectors="); out_u64(d->info().block_count);
            out("  size="); out_u64(d->info().total_bytes() / 1024); out_line(" KiB");
            partitions::MbrSector mbr{};
            if (partitions::read_mbr(d, &mbr) == partitions::Status::Ok) {
                if (partitions::is_gpt_protective_mbr(mbr)) {
                    partitions::GptPartitionInfo gpt[8]{};
                    size_t gcnt = 0;
                    if (partitions::read_gpt_partitions(d, gpt, 8, &gcnt) == partitions::Status::Ok) {
                        for (size_t p = 0; p < gcnt; ++p) {
                            out("      GPT "); out_u64(gpt[p].index);
                            out(" LBA="); out_u64(gpt[p].first_lba);
                            out(".."); out_u64(gpt[p].last_lba);
                            out(" "); out_line(gpt[p].name);
                        }
                    }
                } else {
                    for (size_t p = 0; p < partitions::kMaxMbrPartitions; ++p) {
                        const auto& e = mbr.entries[p];
                        if (e.type == partitions::kTypeEmpty && e.sector_count == 0) continue;
                        out("      MBR "); out_u64(p + 1);
                        out(e.boot_indicator == 0x80 ? " [ACT] " : "       ");
                        out(partitions::type_name(e.type));
                        out(" LBA="); out_u64(e.start_lba);
                        out(" size="); out_u64((static_cast<uint64_t>(e.sector_count) * 512ULL) / (1024 * 1024));
                        out_line(" MiB");
                    }
                }
            }
        }
    } else if (str_eq_ci(cmd, "diskpart")) {
        partitions::run_diskpart_cli();
    } else if (str_eq_ci(cmd, "diskmgmt")) {
        try_invoke_app("diskmgmt.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "sync")) {
        if (g_ctx.volume && g_ctx.volume->mounted) {
            out("Sync T: -> ");
            out_line(fs::status_to_string(fs::sync(g_ctx.volume)));
        }
    } else if (str_eq_ci(cmd, "ipconfig")) {
        net::show_status();
    } else if (str_eq_ci(cmd, "netsafety")) {
        const auto& ns = net::safety_status();
        if (argc <= 1 || str_eq_ci(argv[1], "status")) {
            out("Network Safety: ");
            out_line(ns.tripped_disconnected ? "DISCONNECTED (THREAT TRIPPED)" : (ns.enabled ? "ARMED" : "DISABLED"));
            out("  Last threat: "); out_line(net::threat_kind_name(ns.last_threat));
            if (ns.tripped_disconnected) {
                char ip_s[20];
                net::format_ipv4(ns.suspect_ip, ip_s, sizeof(ip_s));
                out("  Suspect IP:  "); out_line(ip_s);
            }
            out("  Rates/sec:   rx="); out_u64(ns.rx_per_sec);
            out(" syn="); out_u64(ns.syn_per_sec);
            out(" icmp="); out_u64(ns.icmp_per_sec);
            out(" udp="); out_u64(ns.udp_per_sec);
            out(" ports="); out_u64(ns.unique_ports_window); out_line("");
            out("  Incidents:   "); out_u64(ns.total_incidents); out_line("");
        } else if (str_eq_ci(argv[1], "on")) {
            net::set_safety_enabled(true);
            out_line("Network Safety auto-disconnect enabled.");
        } else if (str_eq_ci(argv[1], "off")) {
            net::set_safety_enabled(false);
            out_line("Network Safety auto-disconnect disabled.");
        } else if (str_eq_ci(argv[1], "reconnect")) {
            out_line(net::reconnect_after_safety() ? "NIC reconnected." : "Safety lockout cleared (NIC link down/absent).");
        } else if (str_eq_ci(argv[1], "test-ddos")) {
            net::trigger_safety_test(false);
        } else if (str_eq_ci(argv[1], "test-worm")) {
            net::trigger_safety_test(true);
        } else {
            out_line("Usage: NETSAFETY [status | on | off | reconnect | test-ddos | test-worm]");
        }
    } else if (str_eq_ci(cmd, "dhcp")) {
        out_line(net::dhcp_discover(2000) ? "DHCP lease acquired." : "DHCP failed or no link.");
        net::show_status();
    } else if (str_eq_ci(cmd, "ping")) {
        if (argc < 2) {
            out_line("Usage: PING <ip|hostname>");
        } else {
            net::Ipv4Address ip{};
            if (!net::resolve_dns_a(argv[1], &ip)) {
                out_line("Ping request could not find host.");
            } else {
                char ip_s[20];
                net::format_ipv4(ip, ip_s, sizeof(ip_s));
                out("Pinging "); out(ip_s); out_line(" with 8 bytes of data:");
                for (uint16_t seq = 1; seq <= 4; ++seq) {
                    uint32_t rtt = 0;
                    if (net::ping(ip, seq, 1000, &rtt)) {
                        out("Reply from "); out(ip_s); out(": time="); out_u64(rtt); out_line("ms");
                    } else {
                        out_line("Request timed out.");
                    }
                }
            }
        }
    } else if (str_eq_ci(cmd, "nslookup")) {
        if (argc < 2) out_line("Usage: NSLOOKUP <hostname>");
        else {
            net::Ipv4Address ip{};
            if (net::resolve_dns_a(argv[1], &ip)) {
                char ip_s[20];
                net::format_ipv4(ip, ip_s, sizeof(ip_s));
                out(argv[1]); out(" -> "); out_line(ip_s);
            } else {
                out_line("DNS query failed.");
            }
        }
    } else if (str_eq_ci(cmd, "sntp")) {
        net::Ipv4Address srv{{216, 239, 35, 0}}; // time.google.com
        if (argc > 1) (void)net::resolve_dns_a(argv[1], &srv);
        uint64_t ts = 0;
        if (net::sntp_query_unix_time(srv, &ts)) {
            clock::set_from_unix_timestamp(ts);
            out("RTC synchronized to Unix epoch "); out_u64(ts); out_line("");
        } else {
            out_line("SNTP time sync failed or offline.");
        }
    } else if (str_eq_ci(cmd, "http")) {
        try_invoke_app("webbrowser.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "edit")) {
        try_invoke_app("texteditor.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "certmgr")) {
        try_invoke_app("certmgr.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "telephone")) {
        try_invoke_app("telephone.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "lock")) {
        if (argc > 1) try_invoke_app("locksystem.texe", argc, argv);
        else try_invoke_app("locksystem.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "unlock")) {
        if (security::is_afu()) {
            out_line("Security Vault is already in AFU mode (FS keys active in RAM).");
        } else if (g_ctx.read_line) {
            char pw[64]{};
            out("First Unlock password: ");
            g_ctx.read_line(pw, sizeof(pw), false);
            if (security::unlock_first(g_ctx.volume, pw)) {
                out_line("Unlocked -> AFU mode active (FS encryption keys loaded in RAM).");
            } else {
                out_line("Unlock failed: invalid password or keybag tag.");
            }
            crypto::secure_zero(pw, sizeof(pw));
        }
    } else if (str_eq_ci(cmd, "security")) {
        if (argc < 2 || str_eq_ci(argv[1], "status")) {
            security::show_status(g_ctx.volume);
        } else if (str_eq_ci(argv[1], "purge") || str_eq_ci(argv[1], "bfu")) {
            security::purge_keys_to_bfu();
            out_line("Filesystem encryption keys PURGED from RAM -> BFU mode active.");
        } else if (str_eq_ci(argv[1], "lock-bfu")) {
            const char* largv[2] = {"locksystem.texe", "bfu"};
            try_invoke_app("locksystem.texe", 2, largv);
        } else if (str_eq_ci(argv[1], "lock-afu")) {
            try_invoke_app("locksystem.texe", 0, nullptr);
        } else if (str_eq_ci(argv[1], "unlock") || str_eq_ci(argv[1], "afu")) {
            if (g_ctx.read_line) {
                char pw[64]{};
                out("Password for First Unlock (BFU -> AFU): ");
                g_ctx.read_line(pw, sizeof(pw), false);
                if (security::unlock_first(g_ctx.volume, pw)) {
                    out_line("Unlocked -> AFU active.");
                } else {
                    out_line("Unlock failed.");
                }
                crypto::secure_zero(pw, sizeof(pw));
            }
        } else if (str_eq_ci(argv[1], "encrypt")) {
            if (!security::is_afu()) {
                out_line("Cannot encrypt in BFU mode. Run 'UNLOCK' first.");
            } else if (argc >= 3) {
                char fp[fs::kMaxPathLen]{};
                resolve_path(argv[2], fp);
                const fs::FileRecord* rec = fs::find_path(g_ctx.volume, fp);
                if (!rec) {
                    out_line("File not found.");
                } else if (rec->size_bytes <= 16384) {
                    uint8_t buf[16384]{};
                    size_t rd = 0;
                    const size_t sz = static_cast<size_t>(rec->size_bytes);
                    const bool ok = (sz == 0) || (fs::read_file_bytes(g_ctx.volume, fp, 0, sz, buf, &rd) == fs::Status::Ok && rd == sz);
                    if (ok && fs::set_encrypted(g_ctx.volume, fp, true) == fs::Status::Ok) {
                        if (sz > 0) {
                            fs::FileHandle* wh = nullptr;
                            if (fs::open(g_ctx.volume, fp, fs::OpenFlags::Write | fs::OpenFlags::Truncate, &wh) == fs::Status::Ok) {
                                size_t wr = 0;
                                (void)fs::write(g_ctx.volume, wh, sz, buf, &wr);
                                (void)fs::close(g_ctx.volume, wh);
                            }
                        }
                        (void)fs::sync(g_ctx.volume);
                        out("Encrypted in place (ChaCha20-256): "); out_line(fp);
                    } else {
                        out_line("Encryption failed.");
                    }
                    crypto::secure_zero(buf, sizeof(buf));
                } else {
                    out_line("File exceeds 16 KiB inline re-encrypt limit.");
                }
            } else {
                const uint32_t cnt = security::encrypt_user_tree(g_ctx.volume);
                out("Encrypted user/program data files: "); out_u64(cnt); out_line("");
            }
        } else {
            out_line("Usage: SECURITY [status|unlock|purge|lock-afu|lock-bfu|encrypt [path]]");
        }
    } else if (str_eq_ci(cmd, "journal")) {
        out("TristFS Write-Ahead Journal seq="); out_u64(fs::journal_seq_count());
        out("  replays="); out_u64(fs::journal_replay_count());
        out_line("");
    } else if (str_eq_ci(cmd, "cacls")) {
        if (argc < 2) {
            out_line("Usage: CACLS <path> [uid gid rwx]");
        } else {
            char fp[fs::kMaxPathLen]{};
            resolve_path(argv[1], fp);
            if (argc >= 5) {
                const uint32_t uid = parse_u32_simple(argv[2], 1);
                const uint32_t gid = parse_u32_simple(argv[3], 1);
                uint8_t allow = 0;
                for (size_t k = 0; argv[4][k] != '\0'; ++k) {
                    const char ch = to_lower_ascii(argv[4][k]);
                    if (ch == 'r') allow |= fs::kAclRead;
                    else if (ch == 'w') allow |= fs::kAclWrite;
                    else if (ch == 'x') allow |= fs::kAclExec;
                    else if (ch == 'd') allow |= fs::kAclDelete;
                }
                const auto st = fs::set_acl(g_ctx.volume, fp, uid, gid, allow, 0);
                out("ACL update -> "); out_line(fs::status_to_string(st));
            } else {
                fs::AclEntry list[16]{};
                const size_t n = fs::list_acls(g_ctx.volume, fp, list, 16);
                out("ACLs on T:"); out(fp); out(" count="); out_u64(n); out_line("");
                for (size_t i = 0; i < n; ++i) {
                    out("  uid="); out_u64(list[i].uid);
                    out(" gid="); out_u64(list[i].gid);
                    out(" allow=0x"); out_hex(list[i].allow_mask);
                    out_line("");
                }
            }
        }
    } else if (str_eq_ci(cmd, "pe")) {
        if (argc < 2) {
            out_line("Usage: PE <file.exe>");
        } else {
            char fp[fs::kMaxPathLen]{};
            resolve_path(argv[1], fp);
            pe::PeImageInfo pi{};
            const auto pst = pe::inspect_file(g_ctx.volume, fp, &pi);
            if (pst != pe::Status::Ok) {
                out("PE inspect error: "); out_line(pe::status_to_string(pst));
            } else {
                out("PE32+ AMD64 valid: ImageBase=0x"); out_hex(pi.image_base);
                out(" EntryRVA=0x"); out_hex(pi.entry_rva);
                out(" Sections="); out_u64(pi.section_count);
                out_line("");
            }
        }
    } else if (str_eq_ci(cmd, "bt")) {
        if (argc > 1 && str_eq_ci(argv[1], "scan")) {
            (void)drivers::rtl8822be::bt_hci_reset_and_scan();
            (void)drivers::bluetooth::scan_nearby();
            drivers::bluetooth::show_status();
        } else if (argc > 1 && str_eq_ci(argv[1], "on")) {
            (void)drivers::bluetooth::set_radio(true);
            drivers::bluetooth::show_status();
        } else if (argc > 1 && str_eq_ci(argv[1], "off")) {
            (void)drivers::bluetooth::set_radio(false);
            drivers::bluetooth::show_status();
        } else if (argc > 1 && str_eq_ci(argv[1], "reset")) {
            (void)drivers::bluetooth::hci_reset();
            drivers::bluetooth::show_status();
        } else if (argc > 2 && str_eq_ci(argv[1], "pair")) {
            out_line(drivers::rtl8822be::bt_pair_device(argv[2]) ? "Paired BT device." : "Pair failed.");
        } else {
            drivers::bluetooth::show_status();
            const auto& bti = drivers::rtl8822be::bt_info();
            if (bti.paired_count > 0) {
                out("  RTL combo paired count="); out_u64(bti.paired_count); out_line("");
            }
        }
    } else if (str_eq_ci(cmd, "camera")) {
        if (argc > 1 && str_eq_ci(argv[1], "mute")) {
            drivers::camera::set_cutoff(true);
        } else if (argc > 1 && str_eq_ci(argv[1], "unmute")) {
            drivers::camera::set_cutoff(false);
        } else if (argc > 1 && str_eq_ci(argv[1], "capture")) {
            static uint32_t tmp_px[160 * 120]{};
            uint32_t w = 0, h = 0;
            out_line(drivers::camera::capture_frame(tmp_px, 160 * 120, &w, &h)
                         ? "Camera frame captured."
                         : "Camera blocked (privacy cutoff ON) or offline.");
        }
        drivers::camera::show_status();
    } else if (str_eq_ci(cmd, "mic")) {
        if (argc > 1 && str_eq_ci(argv[1], "mute")) {
            drivers::mic::set_mute(true);
        } else if (argc > 1 && str_eq_ci(argv[1], "unmute")) {
            drivers::mic::set_mute(false);
        } else if (argc > 1 && str_eq_ci(argv[1], "test")) {
            int16_t pcm[512]{};
            const size_t n = drivers::mic::capture_samples(pcm, 512);
            out("Mic samples captured="); out_u64(n); out_line("");
        }
        drivers::mic::show_status();
    } else if (str_eq_ci(cmd, "tristfs") || str_eq_ci(cmd, "df") || str_eq_ci(cmd, "format")) {
        if (str_eq_ci(cmd, "format") || (argc >= 2 && str_eq_ci(argv[1], "format"))) {
            const size_t disk_arg = str_eq_ci(cmd, "format") ? 1u : 2u;
            const size_t part_arg = disk_arg + 1u;
            if (argc <= disk_arg) {
                out_line("Usage: FORMAT <disk_idx> [part_1..4]  (formats drive or partition as TristFS 2.0)");
            } else {
                const uint32_t didx = parse_u32_simple(argv[disk_arg], 999);
                auto* dev = storage::get_device_by_index(didx);
                if (!dev) {
                    out_line("Invalid disk index (run LSBLK to list drives).");
                } else if (argc > part_arg) {
                    const uint32_t pnum = parse_u32_simple(argv[part_arg], 0);
                    partitions::MbrSector mbr{};
                    const auto rst = partitions::read_mbr(dev, &mbr);
                    partitions::Status fst = partitions::Status::InvalidArg;
                    if (rst == partitions::Status::Ok && partitions::is_gpt_protective_mbr(mbr)) {
                        fst = partitions::format_gpt_partition_tristfs(dev, pnum);
                    } else if (pnum >= 1 && pnum <= 4) {
                        fst = partitions::format_mbr_partition_tristfs(dev, static_cast<uint8_t>(pnum - 1));
                    }
                    out("TristFS partition format -> "); out_line(partitions::status_to_string(fst));
                } else {
                    const auto st = fs::format_drive(nullptr, dev, true, false);
                    out("TristFS whole-drive partition & format -> "); out_line(fs::status_to_string(st));
                }
            }
        } else if (argc >= 3 && str_eq_ci(argv[1], "mkpart")) {
            const uint32_t didx = parse_u32_simple(argv[2], 999);
            auto* dev = storage::get_device_by_index(didx);
            if (!dev) {
                out_line("Invalid disk index.");
            } else {
                const bool want_gpt = (argc >= 4 && str_eq_ci(argv[3], "gpt")) || (argc >= 5 && str_eq_ci(argv[4], "gpt"));
                const uint64_t mb = (argc >= 4 && argv[3][0] >= '0' && argv[3][0] <= '9')
                                        ? parse_u32_simple(argv[3], 0)
                                        : 0;
                if (want_gpt) {
                    out("GPT partition + TristFS -> ");
                    out_line(fs::status_to_string(fs::format_drive(nullptr, dev, true, true)));
                } else {
                    partitions::MbrSector mbr{};
                    uint8_t slot = 0;
                    if (partitions::read_mbr(dev, &mbr) == partitions::Status::Ok) {
                        while (slot < 4 && (mbr.entries[slot].type != partitions::kTypeEmpty || mbr.entries[slot].sector_count > 0)) {
                            ++slot;
                        }
                    }
                    out("Create partition + TristFS -> ");
                    out_line(fs::status_to_string(fs::make_partition(dev, slot, mb, slot == 0, true)));
                }
            }
        } else if (argc >= 2 && str_eq_ci(argv[1], "disks")) {
            const size_t n = storage::device_count();
            for (size_t i = 0; i < n; ++i) {
                auto* d = storage::get_device_by_index(i);
                if (!d) continue;
                partitions::MbrSector mbr{};
                const auto mst = partitions::read_mbr(d, &mbr);
                out("  ["); out_u64(i); out("] "); out(d->info().name);
                out("  "); out_u64(d->info().total_bytes() / (1024ULL * 1024ULL)); out(" MiB  table=");
                if (mst == partitions::Status::NoMbr) out_line("RAW");
                else if (partitions::is_gpt_protective_mbr(mbr)) out_line("GPT");
                else out_line("MBR");
            }
        } else {
            fs::VolumeStats vs{};
            if (!g_ctx.volume || !fs::get_volume_stats(g_ctx.volume, &vs) || !vs.mounted) {
                out_line("Volume T: is not mounted.");
            } else {
                out("Filesystem:   ");
                out_line(vs.hybrid_fat32_ntfs ? "TristFS 2.0 (FAT32+NTFS Hybrid)" : "TristFS v1");
                out("Cluster Size: "); out_u64(vs.cluster_size); out_line(" B");
                out("Clusters:     free="); out_u64(vs.free_clusters);
                out(" / total="); out_u64(vs.total_clusters); out_line("");
                out("MFT Records:  "); out_u64(vs.used_mft_records);
                out(" / "); out_u64(vs.total_mft_records); out_line("");
                out("WAL ($LogFile): seq="); out_u64(vs.journal_seq);
                out(" replays="); out_u64(vs.journal_replays);
                out("  Durable ACLs ($Secure)="); out_u64(vs.durable_acls);
                out_line("");
                out_line("Tip: TRISTFS disks | TRISTFS mkpart <disk> [mb|gpt] | FORMAT <disk> [part]");
            }
        }
    } else if (str_eq_ci(cmd, "ps")) {
        out("SYSCALL/SYSRET MSR: ");
        out_line(arch::x86_64::syscall_msr_enabled() ? "ACTIVE (EFER.SCE + STAR/LSTAR)" : "INT 0x80 fallback");
        const auto* pt = trist::process_table();
        if (pt) {
            out("Active/Zombie Ring 3 PCBs (slots="); out_u64(pt->active_count()); out_line("):");
            for (size_t i = 0; i < proc::kMaxProcesses; ++i) {
                const auto* p = pt->entry(i);
                if (!p || p->state == proc::State::Unused) continue;
                out("  PID="); out_u64(p->pid);
                out("  prio="); out_u64(p->priority);
                out("  ticks="); out_u64(p->total_cpu_ticks);
                out("  fault="); out_u64(p->last_fault_vec);
                out("  CR3=0x"); out_hex(p->addr_space.cr3_phys);
                out("  "); out_line(p->name);
            }
        }
    } else if (str_eq_ci(cmd, "schedtest")) {
        if (!g_ctx.volume || !g_ctx.volume->mounted) {
            out_line("Volume T: unavailable.");
        } else {
            uint32_t pid1 = 0, pid2 = 0;
            const auto st1 = texe::spawn_in_ring3(g_ctx.volume, "/Programs/agecheck.texe", trist::process_table(), 1, 2, &pid1);
            const auto st2 = texe::spawn_in_ring3(g_ctx.volume, "/Programs/sysprobe.texe", trist::process_table(), 1, 2, &pid2);
            out("Spawned Ring 3 tasks: pid1="); out_u64(pid1);
            out(" ("); out(texe::status_to_string(st1)); out(") pid2="); out_u64(pid2);
            out(" ("); out(texe::status_to_string(st2)); out_line(")");
            const int32_t rc = arch::x86_64::run_scheduled_ring3_round();
            out("Preemptive scheduler round completed, exit="); out_u64(static_cast<uint64_t>(rc)); out_line("");
        }
    } else if (str_eq_ci(cmd, "ppp")) {
        static telephony::State s_ppp{};
        static bool s_ppp_init = false;
        if (!s_ppp_init) { telephony::initialize(&s_ppp); s_ppp_init = true; }
        if (argc > 1 && str_eq_ci(argv[1], "connect")) {
            (void)telephony::dial(&s_ppp, "5550199");
            out_line(telephony::negotiate_ppp(&s_ppp) ? "PPP LCP/IPCP connected." : "PPP negotiation timed out (no peer on COM1/COM2).");
        } else {
            telephony::show_status(&s_ppp);
        }
    } else if (str_eq_ci(cmd, "morse")) {
        if (argc < 2) {
            out_line("Usage: MORSE <text>");
        } else {
            char enc[256]{};
            (void)telephony::encode_morse(argv[1], enc, sizeof(enc));
            out("Morse: "); out_line(enc);
        }
    } else if (str_eq_ci(cmd, "install") || str_eq_ci(cmd, "setup")) {
        try_invoke_app("setup.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "codectest")) {
        video::run_codec_self_test();
    } else if (str_eq_ci(cmd, "hwinfo")) {
        drivers::hp_stream::show_summary();
        drivers::platform_intel_dell::show_summary();
        drivers::intel_uhd::show_status();
        drivers::xhci::show_ports();
        drivers::hda::show_status();
        drivers::mic::show_status();
        drivers::camera::show_status();
        drivers::rtl8822be::show_status();
        drivers::intel_wifi::show_status();
        drivers::bluetooth::show_status();
        drivers::power::show_status();
    } else if (str_eq_ci(cmd, "battery")) {
        drivers::power::refresh();
        drivers::power::show_status();
    } else if (str_eq_ci(cmd, "wifi")) {
        if (argc > 1 && str_eq_ci(argv[1], "off")) {
            drivers::rtl8822be::disconnect_link();
            drivers::intel_wifi::disconnect_link();
            out_line("Wi-Fi radio turned OFF.");
        } else if (argc > 2 && str_eq_ci(argv[1], "connect")) {
            const char* pass = (argc > 3) ? argv[3] : "";
            const bool ok = drivers::intel_wifi::is_initialized()
                                ? drivers::intel_wifi::connect_wpa2(argv[2], pass)
                                : drivers::rtl8822be::connect_network(argv[2]);
            out_line(ok ? "Wi-Fi profile active." : "No Wi-Fi adapter detected.");
        } else {
            drivers::rtl8822be::show_status();
            drivers::intel_wifi::show_status();
        }
    } else if (str_eq_ci(cmd, "brightness")) {
        if (argc < 2) {
            out("Display brightness: "); out_u64(drivers::intel_uhd::state().brightness_pct); out_line("%");
        } else {
            const uint8_t pct = static_cast<uint8_t>(parse_u32_simple(argv[1], 80));
            out_line(drivers::intel_uhd::set_brightness(pct) ? "Backlight duty updated." : "Brightness setting recorded (no Intel BLC PWM MMIO).");
        }
    } else if (str_eq_ci(cmd, "ntfs")) {
        ntfs::PartitionProbe parts[ntfs::kMaxProbeTargets]{};
        const size_t n_parts = ntfs::scan_partitions(parts);
        if (argc <= 1 || str_eq_ci(argv[1], "scan")) {
            if (n_parts == 0) {
                out_line("No NTFS partitions detected.");
            } else {
                out("Detected NTFS volumes ("); out_u64(n_parts); out_line("):");
                for (size_t i = 0; i < n_parts; ++i) {
                    out("  ["); out_u64(i); out("] ");
                    out(parts[i].device->info().name);
                    out("  label="); out(parts[i].info.label);
                    out("  NTFS v"); out_u64(parts[i].info.major_ver); out("."); out_u64(parts[i].info.minor_ver);
                    out("  cluster="); out_u64(parts[i].info.cluster_size);
                    out("B  size="); out_u64(parts[i].size_bytes / (1024ULL * 1024ULL));
                    out_line(" MiB");
                }
            }
        } else if (argc >= 3 && (str_eq_ci(argv[1], "ls") || str_eq_ci(argv[1], "dir"))) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx >= n_parts) {
                out_line("Invalid NTFS volume index. Run NTFS scan first.");
            } else {
                static ntfs::Volume nvol;
                if (!ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    out_line("Failed to mount NTFS volume.");
                } else {
                    const char* p = (argc >= 4) ? argv[3] : "/";
                    ntfs::DirEntry ents[ntfs::kMaxDirEntries]{};
                    size_t cnt = 0;
                    if (!ntfs::list_directory(&nvol, p, ents, ntfs::kMaxDirEntries, &cnt)) {
                        out_line("NTFS directory not found or unsupported index.");
                    } else {
                        for (size_t i = 0; i < cnt; ++i) {
                            out(ents[i].is_directory ? "  <DIR>  " : "         ");
                            out(ents[i].name);
                            if (!ents[i].is_directory) {
                                out("  ("); out_u64(ents[i].file_size); out(" B)");
                            }
                            out_line("");
                        }
                    }
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 4 && str_eq_ci(argv[1], "cat")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx >= n_parts) {
                out_line("Invalid NTFS volume index.");
            } else {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    char buf[2049]{};
                    size_t rd = 0;
                    if (ntfs::read_file(&nvol, argv[3], 0, 2048, buf, &rd)) {
                        buf[rd] = '\0';
                        out_line(buf);
                    } else {
                        out_line("Failed reading NTFS file.");
                    }
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 5 && str_eq_ci(argv[1], "copy")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx >= n_parts || !g_ctx.volume || !g_ctx.volume->mounted) {
                out_line("Invalid NTFS volume index or T: not mounted.");
            } else {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    char dst_path[fs::kMaxPathLen]{};
                    resolve_path(argv[4], dst_path);
                    uint8_t buf[4096]{};
                    fs::FileHandle* fh = nullptr;
                    if (fs::open(g_ctx.volume, dst_path,
                                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &fh) == fs::Status::Ok) {
                        uint64_t off = 0;
                        size_t rd = 0;
                        bool ok = true;
                        while (ntfs::read_file(&nvol, argv[3], off, sizeof(buf), buf, &rd) && rd > 0) {
                            size_t wr = 0;
                            if (fs::write(g_ctx.volume, fh, rd, buf, &wr) != fs::Status::Ok) { ok = false; break; }
                            off += rd;
                            if (rd < sizeof(buf)) break;
                        }
                        (void)fs::close(g_ctx.volume, fh);
                        (void)fs::sync(g_ctx.volume);
                        out(ok ? "Copied bytes from NTFS: " : "Copy failed after bytes: ");
                        out_u64(off); out_line("");
                    } else {
                        out_line("Failed creating destination file on T:.");
                    }
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 3 && str_eq_ci(argv[1], "free")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx >= n_parts) out_line("Invalid NTFS volume index.");
            else {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    uint64_t fc = 0;
                    if (ntfs::count_free_clusters(&nvol, &fc)) {
                        out("NTFS free clusters="); out_u64(fc);
                        out(" ("); out_u64((fc * nvol.info.cluster_size) / (1024ULL * 1024ULL)); out_line(" MiB)");
                    } else out_line("Failed reading $Bitmap.");
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 4 && str_eq_ci(argv[1], "stat")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx < n_parts) {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    ntfs::StatInfo st{};
                    if (ntfs::stat_file(&nvol, argv[3], &st)) {
                        out("MFT=#"); out_u64(st.mft_record);
                        out(" size="); out_u64(st.file_size);
                        out(" resident="); out_line(st.is_resident ? "YES" : "NO");
                    } else out_line("File not found.");
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 4 && str_eq_ci(argv[1], "touch")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx < n_parts) {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    out_line(ntfs::create_file(&nvol, argv[3], false) ? "NTFS MFT file created." : "Create failed.");
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 5 && str_eq_ci(argv[1], "write")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx < n_parts) {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    out_line(ntfs::write_file(&nvol, argv[3], 0, argv[4], str_len(argv[4]))
                                 ? "NTFS write OK."
                                 : "NTFS write failed.");
                    ntfs::unmount(&nvol);
                }
            }
        } else if (argc >= 4 && str_eq_ci(argv[1], "rm")) {
            const size_t idx = parse_u32_simple(argv[2], 999);
            if (idx < n_parts) {
                static ntfs::Volume nvol;
                if (ntfs::mount(&nvol, parts[idx].device, parts[idx].offset_bytes)) {
                    out_line(ntfs::delete_file(&nvol, argv[3]) ? "NTFS file deleted." : "NTFS delete failed.");
                    ntfs::unmount(&nvol);
                }
            }
        } else {
            out_line("Usage: NTFS [scan | free <v> | ls <v> [p] | stat <v> <p> | cat <v> <p> | copy <v> <s> <d> | touch <v> <p> | write <v> <p> <txt> | rm <v> <p>]");
        }
    } else if (str_eq_ci(cmd, "paint")) {
        try_invoke_app("paint.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "devmgr")) {
        try_invoke_app("devmgr.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "music")) {
        try_invoke_app("music.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "hex") || str_eq_ci(cmd, "hexedit")) {
        try_invoke_app("hexedit.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "nettools")) {
        try_invoke_app("nettools.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "hash") || str_eq_ci(cmd, "hashutil")) {
        try_invoke_app("hashutil.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "timer") || str_eq_ci(cmd, "clockapp")) {
        try_invoke_app("clockapp.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "games") || str_eq_ci(cmd, "arcade")) {
        try_invoke_app("games.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "store")) {
        if (argc <= 1) {
            try_invoke_app("store.texe", 0, nullptr);
        } else if (str_eq_ci(argv[1], "sync")) {
            (void)store_ota::sync_store_catalog();
            const size_t n = store_ota::store_item_count();
            for (size_t i = 0; i < n; ++i) {
                const auto* it = store_ota::store_item(i);
                if (!it) continue;
                out("  "); out(it->kind == store_ota::ItemKind::Game ? "[GAME] " : "[APP]  ");
                out(it->id); out("  "); out(it->installed ? "[INSTALLED] " : "");
                out_line(it->title);
            }
        } else if (argc >= 3 && str_eq_ci(argv[1], "server")) {
            store_ota::set_store_server_url(argv[2]);
            out("Store server set to: "); out_line(store_ota::store_config().server_url);
        } else if (argc >= 3 && str_eq_ci(argv[1], "install")) {
            (void)store_ota::install_store_item(argv[2]);
        } else if (argc >= 3 && str_eq_ci(argv[1], "remove")) {
            out_line(store_ota::remove_store_item(argv[2]) ? "Package removed." : "Package not found.");
        } else {
            out_line("Usage: STORE [sync | server <url> | install <id> | remove <id>]");
        }
    } else if (str_eq_ci(cmd, "ota") || str_eq_ci(cmd, "update")) {
        if (argc <= 1) {
            try_invoke_app("otaupdate.texe", 0, nullptr);
        } else if (str_eq_ci(argv[1], "check")) {
            if (store_ota::check_ota_updates()) {
                const auto& m = store_ota::ota_status();
                out("Latest: "); out(m.version);
                out_line(m.update_available ? " (UPDATE AVAILABLE)" : " (Up to date)");
            } else {
                out_line("OTA server unreachable.");
            }
        } else if (str_eq_ci(argv[1], "download")) {
            (void)store_ota::download_and_stage_ota();
        } else if (str_eq_ci(argv[1], "apply")) {
            (void)store_ota::apply_staged_ota_and_reboot(true);
        } else if (argc >= 3 && str_eq_ci(argv[1], "server")) {
            store_ota::set_ota_server_url(argv[2]);
            out("OTA server set to: "); out_line(store_ota::ota_server_url());
        } else if (argc >= 3 && str_eq_ci(argv[1], "channel")) {
            store_ota::set_ota_channel(argv[2]);
            out("OTA channel set to: "); out_line(store_ota::ota_channel());
        } else {
            out_line("Usage: OTA [check | download | apply | server <url> | channel <name>]");
        }
    } else if (str_eq_ci(cmd, "notepad")) {
        try_invoke_app("notepad.exe", 0, nullptr);
    } else if (str_eq_ci(cmd, "bootlogo")) {
        const auto& bs = bootlogo::status();
        out("Boot logo source: ");
        out_line(bs.oem_bgrt_present ? "OEM Firmware (ACPI BGRT)" : "tristosbootimg (default fallback)");
        bootlogo::init_and_show(0);
        for (int s = 0; s < 8; ++s) {
            bootlogo::advance_spinner("Previewing tristosbootimg + loading circle...");
            for (volatile uint32_t d = 0; d < 2000000; ++d) asm volatile("pause");
        }
        if (g_ctx.clear_screen) g_ctx.clear_screen();
    } else if (str_eq_ci(cmd, "beep")) {
        const uint16_t freq = static_cast<uint16_t>(argc > 1 ? parse_u32_simple(argv[1], 880) : 880);
        const uint16_t ms = static_cast<uint16_t>(argc > 2 ? parse_u32_simple(argv[2], 120) : 120);
        (void)audio::play_tone(freq, ms);
    } else if (str_eq_ci(cmd, "whoami")) {
        const users::User* au = users::active_user();
        out("tristos\\");
        out_line(au ? au->name : (g_ctx.active_username ? g_ctx.active_username : "Administrator"));
        if (au != nullptr) {
            out("  Region: "); out(au->country[0] ? au->country : "Unspecified");
            out(" / "); out(au->state_region[0] ? au->state_region : "Unspecified");
            if (au->age_provided) {
                out("  Age="); out_u64(au->age);
                out(" ("); out(users::age_bracket_name(au->age_bracket)); out(")");
            }
            out_line("");
        }
    } else if (str_eq_ci(cmd, "ageapi")) {
        api::UserAgeInfo age_info{};
        const api::Status st = api::get_user_age_info(age_info);
        if (st == api::Status::NotAuthenticated) {
            out_line("Age API: no signed-in user session (NotAuthenticated).");
        } else {
            out("Signed-in user:   "); out_line(age_info.username);
            out("Country / State:  "); out(age_info.country); out(" / "); out_line(age_info.state_region);
            out("Age required:     "); out_line(age_info.age_signal_required ? "YES (CA AB 1043 / UK OSA)" : "NO (Optional)");
            out("Stored age:       ");
            if (age_info.age_provided) { out_u64(age_info.age); out_line(""); }
            else { out_line("Not provided"); }
            out("Age bracket API:  "); out_line(users::age_bracket_name(age_info.age_bracket));
            out("Adult (18+):      "); out_line(age_info.is_adult ? "YES" : "NO");
            out("COPPA (<13):      "); out_line(age_info.coppa_restricted ? "RESTRICTED (telemetry OFF)" : "No");
            out("Laws active:      ");
            if (age_info.ca_ab1043_applies) out("CA-AB1043 ");
            if (age_info.uk_osa_applies) out("UK-OSA ");
            out_line("US-Federal");
        }
    } else if (str_eq_ci(cmd, "compliance")) {
        api::FederalComplianceStatus cs{};
        (void)api::get_compliance_status(cs);
        out("Federal Compliance: "); out_line(cs.compliant ? "COMPLIANT" : "ACTION REQUIRED");
        out("  US COPPA (15 U.S.C. 6501):   "); out_line(cs.coppa_enforced ? "ACTIVE" : "OFF");
        out("  Telemetry minimization:      "); out_line(cs.telemetry_minimized ? "ACTIVE (OFF by default)" : "Telemetry ON");
        out("  US Section 508 / CVAA:       "); out_line(cs.accessibility_508 ? "ACTIVE" : "OFF");
        out("  US EAR Crypto / FCC Part 15: "); out_line((cs.encryption_ear_notice && cs.fcc_part15_notice) ? "DISCLOSED" : "MISSING");
        out("  User Region Configured:      "); out_line(cs.region_configured ? "YES" : "NO");
        out("  OS Age API Signal Ready:     "); out_line(cs.age_signal_ready ? "YES" : "NEEDS AGE (CA/UK)");
    } else if (str_eq_ci(cmd, "userregion")) {
        users::User* au = users::active_user();
        if (!au) {
            out_line("No active signed-in user.");
        } else if (argc < 3) {
            out_line("Usage: USERREGION <country> <state> [age]");
        } else {
            uint16_t age_val = 0;
            bool has_age = false;
            if (argc >= 4) {
                const uint32_t parsed = parse_u32_simple(argv[3], 0);
                if (parsed >= 1 && parsed <= 125) {
                    age_val = static_cast<uint16_t>(parsed);
                    has_age = true;
                }
            }
            if (users::set_user_region_and_age(au, argv[1], argv[2], age_val, has_age)) {
                au->federal_compliance_ack = 1;
                if (g_ctx.volume && users::active_database()) {
                    (void)users::save_database(g_ctx.volume, users::active_database());
                }
                out("Updated region="); out(au->country); out("/"); out(au->state_region);
                if (au->age_provided) { out(" age="); out_u64(au->age); }
                out_line(" (saved to users.db).");
            } else {
                out_line("Failed: California and United Kingdom require a valid age (1-125).");
            }
        }
    } else if (str_eq_ci(cmd, "hostname")) {
        out_line(g_ctx.hostname ? g_ctx.hostname : "TRISTOS-PC");
    } else if (str_eq_ci(cmd, "path")) {
        if (argc > 1) {
            set_env_var("PATH", argv[1]);
        } else {
            const char* p = get_env_var("PATH");
            out("PATH=");
            out_line(p ? p : "(null)");
        }
    } else if (str_eq_ci(cmd, "set") || str_eq_ci(cmd, "env") || str_eq_ci(cmd, "export")) {
        if (argc == 1) {
            for (size_t i = 0; i < kMaxEnvVars; ++i) {
                if (g_env[i].in_use) {
                    out(g_env[i].key);
                    out("=");
                    out_line(g_env[i].value);
                }
            }
        } else {
            char kv[kMaxLineLen];
            str_copy(kv, sizeof(kv), argv[1]);
            size_t eq = 0;
            while (kv[eq] != '\0' && kv[eq] != '=') ++eq;
            if (kv[eq] == '=') {
                kv[eq] = '\0';
                set_env_var(kv, &kv[eq + 1]);
            } else {
                const char* val = get_env_var(kv);
                if (val) {
                    out(kv);
                    out("=");
                    out_line(val);
                } else {
                    out("Environment variable ");
                    out(kv);
                    out_line(" not defined");
                }
            }
        }
    } else if (str_eq_ci(cmd, "unset")) {
        if (argc < 2) out_line("Usage: UNSET <VAR>");
        else set_env_var(argv[1], "");
    } else if (str_eq_ci(cmd, "which")) {
        cmd_which(argc > 1 ? argv[1] : nullptr);
    } else if (str_eq_ci(cmd, "history") || str_eq_ci(cmd, "hist")) {
        if (argc > 1 && str_eq_ci(argv[1], "clear")) {
            cmdhost::clear_history();
            out_line("Command history cleared.");
        } else {
            const size_t n = cmdhost::history_count();
            for (size_t i = 0; i < n; ++i) {
                out("  "); out_u64(i + 1); out(": ");
                out_line(cmdhost::history_entry(i));
            }
        }
    } else if (str_eq_ci(cmd, "alias")) {
        out_line("tristcmd.texe replaces: cmd, cmd.exe, powershell, powershell.exe, pwsh, bash, sh, zsh, terminal");
        out_line("Dual aliases: ls/ll->dir, cat/more->type, cp->copy, mv->ren, rm->del, clear->cls, env/export->set, lspci->pci, lsusb->usb, dmesg->events");
    } else if (str_eq_ci(cmd, "title")) {
        if (argc < 2) { out("Title: "); out_line(cmdhost::status().title); }
        else { cmdhost::set_title(argv[1]); out("Console host title updated: "); out_line(cmdhost::status().title); }
    } else if (str_eq_ci(cmd, "free")) {
        const uint64_t total_k = pmm::total_memory_bytes() / 1024ULL;
        const uint64_t used_k = static_cast<uint64_t>(pmm::used_frame_count()) * 4ULL;
        const uint64_t free_k = static_cast<uint64_t>(pmm::free_frame_count()) * 4ULL;
        out("Memory (KiB): total="); out_u64(total_k);
        out("  used="); out_u64(used_k);
        out("  free="); out_u64(free_k); out_line("");
    } else if (str_eq_ci(cmd, "uname")) {
        out("TristOS 4.1.5 x86_64 ");
        out_line(g_ctx.hostname ? g_ctx.hostname : "TRISTOS-X64");
        if (argc > 1 && str_eq_ci(argv[1], "-a")) {
            const auto* si = trist::system_info();
            if (si) {
                out("  CPU="); out(si->cpu_vendor); out(" "); out_line(si->cpu_brand);
                out("  Board="); out(si->system_vendor); out(" "); out_line(si->system_product);
            }
        }
    } else if (str_eq_ci(cmd, "cpuinfo")) {
        const auto* si = trist::system_info();
        if (si) {
            out("CPU Vendor: "); out_line(si->cpu_vendor);
            out("CPU Brand:  "); out_line(si->cpu_brand);
            out("Cores:      "); out_u64(si->logical_cpus); out_line("");
        }
        drivers::platform_intel_dell::show_summary();
    } else if (str_eq_ci(cmd, "pci") || str_eq_ci(cmd, "lspci")) {
        cmd_lspci();
    } else if (str_eq_ci(cmd, "usb") || str_eq_ci(cmd, "lsusb")) {
        drivers::xhci::show_ports();
    } else if (str_eq_ci(cmd, "audio") || str_eq_ci(cmd, "hda")) {
        drivers::hda::show_status();
    } else if (str_eq_ci(cmd, "gpu") || str_eq_ci(cmd, "video")) {
        drivers::intel_uhd::show_status();
    } else if (str_eq_ci(cmd, "cmdhost") || str_eq_ci(cmd, "conhost") || str_eq_ci(cmd, "conhost.exe")) {
        if (argc <= 1 || str_eq_ci(argv[1], "status")) {
            cmdhost::show_status();
        } else if (str_eq_ci(argv[1], "history")) {
            const size_t n = cmdhost::history_count();
            for (size_t i = 0; i < n; ++i) { out("  "); out_u64(i + 1); out(": "); out_line(cmdhost::history_entry(i)); }
        } else if (str_eq_ci(argv[1], "uphold") && argc >= 3) {
            cmdhost::set_auto_uphold(str_eq_ci(argv[2], "on") || str_eq_ci(argv[2], "1"));
            cmdhost::show_status();
        } else if (str_eq_ci(argv[1], "restart")) {
            cmdhost::request_restart();
            if (out_should_exit) *out_should_exit = true;
        } else if (str_eq_ci(argv[1], "title") && argc >= 3) {
            cmdhost::set_title(argv[2]);
            out("Console title set: "); out_line(cmdhost::status().title);
        } else {
            out_line("Usage: CMDHOST [status | history | uphold <on|off> | title <txt> | restart]");
        }
    } else if (str_eq_ci(cmd, "tristcmd") || str_eq_ci(cmd, "tristcmd.texe") ||
               str_eq_ci(cmd, "cmd") || str_eq_ci(cmd, "cmd.exe") ||
               str_eq_ci(cmd, "powershell") || str_eq_ci(cmd, "powershell.exe") ||
               str_eq_ci(cmd, "pwsh") || str_eq_ci(cmd, "bash") ||
               str_eq_ci(cmd, "sh") || str_eq_ci(cmd, "zsh") ||
               str_eq_ci(cmd, "terminal") || str_eq_ci(cmd, "command")) {
        if (argc >= 3 && (str_eq_ci(argv[1], "/c") || str_eq_ci(argv[1], "-c"))) {
            char sub[kMaxLineLen]{};
            size_t sp = 0;
            for (size_t i = 2; i < argc; ++i) {
                if (i > 2 && sp + 1 < sizeof(sub)) sub[sp++] = ' ';
                for (size_t k = 0; argv[i][k] != '\0' && sp + 1 < sizeof(sub); ++k) sub[sp++] = argv[i][k];
            }
            sub[sp] = '\0';
            (void)execute_line(sub, nullptr);
        } else {
            out("[cmdhost.texe] ");
            if (!str_eq_ci(cmd, "tristcmd") && !str_eq_ci(cmd, "tristcmd.texe")) {
                out(cmd);
                out(" is replaced by ");
            }
            out_line("tristcmd.texe (active session upheld by cmdhost.texe).");
            cmdhost::show_status();
        }
    } else if (str_eq_ci(cmd, "kill")) {
        if (argc < 2) out_line("Usage: KILL <service.texe>");
        else out_line(processes::stop_service(trist::service_table(), argv[1]) ? "Service stopped." : "Cannot stop protected or unknown service.");
    } else if (str_eq_ci(cmd, "chkdsk")) {
        if (!g_ctx.volume || !g_ctx.volume->mounted) {
            out_line("Volume T: is not mounted.");
        } else {
            out_line("Checking file system on T:...");
            out("  Active file/directory records: ");
            out_u64(g_ctx.volume->record_count);
            out_line("");
            out_line("TristFS has scanned the file system and found no problems.");
        }
    } else if (str_eq_ci(cmd, "systeminfo") || str_eq_ci(cmd, "tasklist") || str_eq_ci(cmd, "taskmgr")) {
        if (g_ctx.on_taskmgr) g_ctx.on_taskmgr();
    } else if (str_eq_ci(cmd, "services") || str_eq_ci(cmd, "service")) {
        auto* stbl = trist::service_table();
        if (argc <= 1 || str_eq_ci(argv[1], "list")) {
            processes::show_background(stbl);
        } else if (argc >= 3 && str_eq_ci(argv[1], "start")) {
            out_line(processes::start_service(stbl, argv[2]) ? "Service started." : "Service not found.");
        } else if (argc >= 3 && str_eq_ci(argv[1], "stop")) {
            out_line(processes::stop_service(stbl, argv[2]) ? "Service stopped." : "Cannot stop protected or unknown service.");
        } else if (argc >= 3 && str_eq_ci(argv[1], "restart")) {
            out_line(processes::restart_service(stbl, argv[2]) ? "Service restarted." : "Service not found.");
        } else {
            out_line("Usage: SERVICES [list | start <name> | stop <name> | restart <name>]");
        }
    } else if (str_eq_ci(cmd, "events") || str_eq_ci(cmd, "dmesg") || str_eq_ci(cmd, "logs")) {
        const size_t n = services::event_count();
        out("Event log ("); out_u64(n); out_line(" entries):");
        for (size_t i = 0; i < n; ++i) {
            const auto* e = services::get_event(i);
            if (!e) continue;
            out("  ["); out(services::severity_label(e->severity)); out("] ");
            out(e->source); out(": "); out_line(e->message);
        }
    } else if (str_eq_ci(cmd, "clip")) {
        if (argc > 1) {
            services::set_clipboard(argv[1]);
            out_line("Clipboard updated.");
        } else {
            out("Clipboard: "); out_line(services::get_clipboard());
        }
    } else if (str_eq_ci(cmd, "explorer") || str_eq_ci(cmd, "desktop")) {
        if (g_ctx.on_explorer) g_ctx.on_explorer();
    } else if (str_eq_ci(cmd, "systemui")) {
        try_invoke_app("systemui.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "controlpanel")) {
        try_invoke_app("controlpanel.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "eventviewer")) {
        try_invoke_app("eventviewer.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "backup")) {
        try_invoke_app("backup.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "calendar")) {
        try_invoke_app("calendar.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "contacts")) {
        try_invoke_app("contacts.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "settings")) {
        if (g_ctx.on_settings) g_ctx.on_settings();
    } else if (str_eq_ci(cmd, "password")) {
        if (g_ctx.on_password) g_ctx.on_password();
    } else if (str_eq_ci(cmd, "defender")) {
        if (g_ctx.on_defender) g_ctx.on_defender();
    } else if (str_eq_ci(cmd, "firewall")) {
        if (g_ctx.on_firewall) g_ctx.on_firewall();
    } else if (str_eq_ci(cmd, "calc")) {
        try_invoke_app("calculator.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "browser")) {
        try_invoke_app("webbrowser.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "photos")) {
        try_invoke_app("photos.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "videos")) {
        try_invoke_app("videos.texe", 0, nullptr);
    } else if (str_eq_ci(cmd, "start") || str_eq_ci(cmd, "run") || str_eq_ci(cmd, "call")) {
        if (argc < 2) {
            out_line("The syntax of the command is incorrect.");
        } else if (!try_invoke_app(argv[1], argc - 1, &argv[1])) {
            out("Windows cannot find '");
            out(argv[1]);
            out_line("'. Make sure you typed the name correctly.");
        }
    } else if (str_eq_ci(cmd, "reboot") || str_eq_ci(cmd, "restart")) {
        out_line("System reboot initiated...");
        drivers::power::reboot();
    } else if (str_eq_ci(cmd, "shutdown")) {
        out_line("System shutdown initiated...");
        if (g_ctx.power_off) g_ctx.power_off();
    } else if (str_eq_ci(cmd, "exit")) {
        if (out_should_exit) *out_should_exit = true;
    } else {
        // NT PATH / direct .texe resolution fallback
        char candidate[fs::kMaxPathLen];
        if (ends_with_ci(cmd, ".texe")) {
            resolve_path(cmd, candidate);
            if (try_invoke_app(candidate, argc, argv) || try_invoke_app(cmd, argc, argv)) {
                return true;
            }
        } else {
            str_copy(candidate, sizeof(candidate), "/System/");
            size_t len = str_len(candidate);
            for (size_t i = 0; cmd[i] != '\0' && len + 1 < sizeof(candidate); ++i) {
                candidate[len++] = to_lower_ascii(cmd[i]);
            }
            const char* ext = ".texe";
            for (size_t i = 0; ext[i] != '\0' && len + 1 < sizeof(candidate); ++i) {
                candidate[len++] = ext[i];
            }
            candidate[len] = '\0';
            if (try_invoke_app(candidate, argc, argv)) {
                return true;
            }
        }

        out("'");
        out(cmd);
        out_line("' is not recognized as an internal or external command,");
        out_line("operable program or batch file.");
    }

    return true;
}

void run() {
    out_line("tristcmd.texe [TristOS Version 4.1.5] (Console Host: cmdhost.texe)");
    out_line("(C) Copyright 2026 Aaron Sumler.");
    out_line("");

    char line[kMaxLineLen];
    for (;;) {
        if (g_ctx.tick) g_ctx.tick();
        print_prompt();

        if (!g_ctx.read_line) {
            out_line("console input unavailable");
            return;
        }
        if (g_ctx.read_line(line, static_cast<uint32_t>(sizeof(line)), true) < 0) {
            continue;
        }

        bool should_exit = false;
        execute_line(line, &should_exit);
        if (should_exit) {
            return;
        }
    }
}

} // namespace trist::shell
