// TRISTOS PROPRIETARY SOURCE-AVAILABLE LICENSE
// Copyright (c) 2026 Aaron Sumler. All Rights Reserved.
// See LICENSE in the repository root or trist::version::license_text() for full terms.

#include "installer.hpp"
#include "clock.hpp"
#include "drivers/power.hpp"
#include "kernel.hpp"
#include "ntfs.hpp"
#include "partitions.hpp"
#include "services.hpp"
#include "texe.hpp"
#include "uefi_boot.hpp"
#include "uefi_esp.hpp"
#include "ui_assets.hpp"
#include "users.hpp"
#include "version.hpp"

namespace trist::installer {
namespace {

inline constexpr uint64_t kBootBinAddr    = 0x7C00ULL;
inline constexpr uint64_t kStage2BinAddr  = 0x8000ULL;
inline constexpr size_t   kStage2BinBytes = 8192;
inline constexpr uint64_t kKernelBinAddr  = 0x10000ULL;
inline constexpr size_t   kKernelBinBytes = 393216; // 768 sectors (matches stage2.asm)

bool g_lite_mode_active = false;
bool g_uefi_boot = false;
const uint8_t* g_uefi_efi_ptr = nullptr;
size_t g_uefi_efi_size = 0;
const uint8_t* g_uefi_kernel_ptr = nullptr;
size_t g_uefi_kernel_size = 0;

void cstr_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) while (i + 1 < cap && src[i] != '\0') { dst[i] = src[i]; ++i; }
    dst[i] = '\0';
}

bool cstr_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

bool begins_with(const char* s, const char* pfx) {
    if (!s || !pfx) return false;
    while (*pfx != '\0' && *s == *pfx) { ++s; ++pfx; }
    return *pfx == '\0';
}

void reboot_pc() {
    console_write_line("Rebooting system...");
    drivers::power::reboot();
}

bool read_install_cfg(fs::Volume* vol, char* out_ver, size_t ver_cap, bool* out_installed) {
    if (out_installed) *out_installed = false;
    if (!vol || !vol->mounted) return false;

    char cfg[256]{};
    size_t rd = 0;
    if (fs::read_file_bytes(vol, "/TristOS/Config/install.cfg", 0, sizeof(cfg) - 1, cfg, &rd) != fs::Status::Ok || rd == 0) {
        return false;
    }
    cfg[rd] = '\0';

    size_t i = 0;
    while (i < rd) {
        size_t line_start = i;
        while (i < rd && cfg[i] != '\n' && cfg[i] != '\r') ++i;
        cfg[i] = '\0';
        const char* line = &cfg[line_start];
        if (begins_with(line, "VERSION=") && out_ver) {
            cstr_copy(out_ver, ver_cap, line + 8);
        } else if (begins_with(line, "INSTALLED=1") && out_installed) {
            *out_installed = true;
        }
        ++i;
    }
    return true;
}

bool write_install_cfg(fs::Volume* vol, const char* prev_ver) {
    if (!vol || !vol->mounted) return false;
    const fs::FileRecord* tristos_dir = fs::find(vol, "TristOS");
    if (tristos_dir && fs::find_child(vol, tristos_dir->inode, "Config") == nullptr) {
        (void)fs::create_directory(vol, tristos_dir->inode, "Config", 0, users::kGroupAdmins);
    }

    fs::FileHandle* h = nullptr;
    if (fs::open(vol, "/TristOS/Config/install.cfg",
                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &h) != fs::Status::Ok) {
        return false;
    }

    char buf[256]{};
    size_t pos = 0;
    auto push = [&](const char* s) {
        for (size_t k = 0; s && s[k] != '\0' && pos + 1 < sizeof(buf); ++k) buf[pos++] = s[k];
    };
    push("INSTALLED=1\nVERSION=");
    push(version::kVersion);
    push("\nEDITION=");
    push(version::kCodename);
    if (prev_ver && prev_ver[0] != '\0') {
        push("\nUPGRADED_FROM=");
        push(prev_ver);
    }
    push("\n");

    size_t w = 0;
    const fs::Status st = fs::write(vol, h, pos, buf, &w);
    (void)fs::close(vol, h);
    (void)fs::sync(vol);
    return st == fs::Status::Ok;
}

bool write_boot_sectors_to_disk(storage::BlockDevice* dev) {
    if (!dev) return false;
    if (dev->info().total_bytes() < partitions::kDefaultBootReserveSectors * 512ULL + 1024ULL * 1024ULL) {
        console_write_line("Error: target drive is too small (need >= 3 MiB).");
        return false;
    }

    const uint16_t mbr_sig = *reinterpret_cast<const volatile uint16_t*>(kBootBinAddr + 510);
    if (mbr_sig != 0xAA55u) {
        console_write_line("Warning: BIOS MBR image not present in low RAM (UEFI boot); skipping MBR write.");
        return true;
    }

    console_write_line("  [1/4] Writing MBR bootstrap (preserving partition table at LBA 0)...");
    partitions::MbrSector mbr{};
    if (partitions::read_mbr(dev, &mbr) != partitions::Status::Ok) {
        for (size_t i = 0; i < partitions::kMaxMbrPartitions; ++i) mbr.entries[i] = partitions::MbrEntry{};
        mbr.signature = partitions::kMbrSignature;
    }
    const auto* boot_src = reinterpret_cast<const uint8_t*>(kBootBinAddr);
    for (size_t i = 0; i < partitions::kMbrBootstrapBytes; ++i) {
        mbr.bootstrap[i] = boot_src[i];
    }
    if (partitions::write_mbr(dev, mbr) != partitions::Status::Ok) {
        return false;
    }

    console_write_line("  [2/4] Writing Stage 2 loader (LBA 1..16)...");
    if (dev->write_bytes(512, kStage2BinBytes, reinterpret_cast<const void*>(kStage2BinAddr)) != storage::Status::Ok) {
        return false;
    }

    console_write_line("  [3/4] Writing TristOS x64 kernel (LBA 17..400)...");
    if (dev->write_bytes(17ULL * 512ULL, kKernelBinBytes, reinterpret_cast<const void*>(kKernelBinAddr)) != storage::Status::Ok) {
        return false;
    }

    return dev->flush() == storage::Status::Ok;
}

void ensure_system_entries(fs::Volume* vol) {
    auto ensure_dir = [&](uint32_t parent, const char* name, uint32_t gid) {
        if (fs::find_child(vol, parent, name) == nullptr) {
            (void)fs::create_directory(vol, parent, name, 0, gid);
        }
    };
    auto ensure_file = [&](uint32_t parent, const char* name, bool world, bool sealed, uint32_t gid) {
        if (fs::find_child(vol, parent, name) == nullptr) {
            (void)fs::create_owned(vol, parent, name, 1, world, sealed, 0, gid);
        }
    };

    ensure_dir(fs::kRootInode, "TristOS", users::kGroupAdmins);
    ensure_dir(fs::kRootInode, "Programs", users::kGroupAdmins);
    ensure_dir(fs::kRootInode, "ProgramData", users::kGroupAdmins);
    ensure_dir(fs::kRootInode, "Users", users::kGroupAdmins);

    const fs::FileRecord* trist_os_dir = fs::find(vol, "TristOS");
    const fs::FileRecord* programs_dir = fs::find(vol, "Programs");
    const fs::FileRecord* program_data_dir = fs::find(vol, "ProgramData");
    const fs::FileRecord* users_dir = fs::find(vol, "Users");

    if (trist_os_dir != nullptr) {
        ensure_dir(trist_os_dir->inode, "System504", users::kGroupAdmins);
        ensure_dir(trist_os_dir->inode, "Drivers", users::kGroupAdmins);
        ensure_dir(trist_os_dir->inode, "Config", users::kGroupAdmins);
        ensure_dir(trist_os_dir->inode, "Temp", users::kGroupAdmins);
        ensure_dir(trist_os_dir->inode, "Logs", users::kGroupAdmins);
    }

    const fs::FileRecord* system_dir = trist_os_dir ? fs::find_child(vol, trist_os_dir->inode, "System504") : nullptr;
    if (system_dir != nullptr) {
        ensure_file(system_dir->inode, "locksystem.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "tristexplorer.texe", false, false, users::kGroupAdmins);
        ensure_file(system_dir->inode, "netd.texe", false, false, users::kGroupAdmins);
        ensure_file(system_dir->inode, "userinit.texe", true, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "settings.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "systemui.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "defender.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "texteditor.texe", false, false, users::kGroupAdmins);
        ensure_file(system_dir->inode, "pdfviewer.texe", false, false, users::kGroupAdmins);
        ensure_file(system_dir->inode, "office.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "telephone.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "sound.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "certmgr.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "controlpanel.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "eventviewer.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "backup.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "setup.texe", true, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "devmgr.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "nettools.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "otaupdate.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "tristcmd.texe", false, true, users::kGroupAdmins);
        ensure_file(system_dir->inode, "cmdhost.texe", false, true, users::kGroupAdmins);
    }

    if (users_dir != nullptr) {
        ensure_file(users_dir->inode, "Public", true, false, users::kGroupUsers);
    }
    if (programs_dir != nullptr) {
        ensure_file(programs_dir->inode, "webbrowser.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "calculator.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "photos.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "videos.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "camera.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "calendar.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "contacts.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "paint.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "music.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "hexedit.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "hashutil.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "clockapp.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "games.texe", false, false, users::kGroupAdmins);
        ensure_file(programs_dir->inode, "store.texe", false, false, users::kGroupAdmins);
    }
    if (program_data_dir != nullptr) {
        ensure_dir(program_data_dir->inode, "Shared", users::kGroupUsers);
        if (fs::find_path(vol, "/ProgramData/Shared/readme.txt") == nullptr) {
            fs::FileHandle* readme_h = nullptr;
            if (fs::open(vol, "/ProgramData/Shared/readme.txt",
                         fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &readme_h) == fs::Status::Ok) {
                const char msg[] = "Welcome to TristOS 4.1.5! Try: PAINT, DEVMGR, MUSIC, HEX, NETTOOLS, HASH, TIMER, GAMES, NTFS, HWINFO, AGEAPI.\n";
                size_t w = 0;
                (void)fs::write(vol, readme_h, sizeof(msg) - 1, msg, &w);
                (void)fs::close(vol, readme_h);
            }
        }
    }

    write_ring3_sysprobe(vol);
    if (fs::find_path(vol, "/TristOS/Config") != nullptr) {
        struct CursorAsset { const char* path; const uint8_t* data; size_t size; };
        const CursorAsset kCursors[] = {
            {"/TristOS/Config/arrow.tcur", ui_assets::kArrowCursorTcur, sizeof(ui_assets::kArrowCursorTcur)},
            {"/TristOS/Config/hand.tcur",  ui_assets::kHandCursorTcur,  sizeof(ui_assets::kHandCursorTcur)},
            {"/TristOS/Config/wait.tcur",  ui_assets::kWaitCursorTcur,  sizeof(ui_assets::kWaitCursorTcur)},
        };
        for (const auto& ca : kCursors) {
            fs::FileHandle* ch = nullptr;
            if (fs::open(vol, ca.path,
                         fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &ch) == fs::Status::Ok) {
                size_t cw = 0;
                (void)fs::write(vol, ch, ca.size, ca.data, &cw);
                (void)fs::close(vol, ch);
            }
        }
    }
    // Ring 3 graphical + audio syscall demo (/Programs/hello_gfx.texe)
    {
        static constexpr uint8_t kGfxCode[] = {
            // sys_draw_rect(240, 140, 480, 220, 0x001E3A5F)
            0x48, 0xBF, 0x8C, 0x00, 0x00, 0x00, 0xF0, 0x00, 0x00, 0x00,
            0x48, 0xBE, 0xDC, 0x00, 0x00, 0x00, 0xE0, 0x01, 0x00, 0x00,
            0xBA, 0x5F, 0x3A, 0x1E, 0x00,
            0xB8, 0x0D, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            // sys_draw_text(264, 170, msg, 0x00FFE066)
            0x48, 0xBF, 0xAA, 0x00, 0x00, 0x00, 0x08, 0x01, 0x00, 0x00,
            0x48, 0x8D, 0x35, 0x3B, 0x00, 0x00, 0x00,
            0xBA, 0x66, 0xE0, 0xFF, 0x00,
            0xB8, 0x0E, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            // sys_write(msg, 43)
            0x48, 0x8D, 0x3D, 0x28, 0x00, 0x00, 0x00,
            0xBE, 0x2B, 0x00, 0x00, 0x00,
            0xB8, 0x01, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            // sys_play_tone(880, 120)
            0xBF, 0x70, 0x03, 0x00, 0x00,
            0xBE, 0x78, 0x00, 0x00, 0x00,
            0xB8, 0x0F, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            // sys_exit(0)
            0x31, 0xFF,
            0xB8, 0x02, 0x00, 0x00, 0x00,
            0xCD, 0x80,
            0xEB, 0xFE,
            // String literal at +108 (43 chars + NUL)
            'R','i','n','g',' ','3',' ','h','e','l','l','o','_','g','f','x','.','t','e','x','e',':',' ',
            'G','O','P',' ','+',' ','A','u','d','i','o',' ','+',' ','i','n','t','8','0','\n','\0'
        };
        texe::Header ghdr{};
        ghdr.magic = texe::kTexeMagic;
        ghdr.version = texe::kTexeVersion1;
        ghdr.header_size = sizeof(texe::Header);
        ghdr.subsystem = texe::Subsystem::UserApp;
        ghdr.flags = static_cast<uint32_t>(texe::ImageFlags::UserMode);
        ghdr.entry_offset = 0;
        ghdr.code_offset = sizeof(texe::Header);
        ghdr.code_size = sizeof(kGfxCode);
        ghdr.bss_size = 0;
        ghdr.stack_reserve = 16384;
        fs::FileHandle* gh = nullptr;
        if (fs::open(vol, "/Programs/hello_gfx.texe",
                     fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &gh) == fs::Status::Ok) {
            size_t gw = 0;
            (void)fs::write(vol, gh, sizeof(ghdr), &ghdr, &gw);
            (void)fs::write(vol, gh, sizeof(kGfxCode), kGfxCode, &gw);
            (void)fs::close(vol, gh);
        }
    }
    // Ring 3 Age API consumer app (/Programs/agecheck.texe -> syscall 23 sys_get_user_age)
    {
        static constexpr uint8_t kAgeCheckCode[] = {
            0x48, 0x83, 0xEC, 0x70,             // sub rsp, 112
            0x48, 0x89, 0xE7,                   // mov rdi, rsp (&UserAgeInfo)
            0xB8, 0x17, 0x00, 0x00, 0x00,       // mov eax, 23 (sys_get_user_age)
            0xCD, 0x80,                         // int 0x80
            0x48, 0x8D, 0x3D, 0x1A, 0x00, 0x00, 0x00, // lea rdi, [rip+0x1A]
            0xBE, 0x2A, 0x00, 0x00, 0x00,       // mov esi, 42
            0xB8, 0x01, 0x00, 0x00, 0x00,       // mov eax, 1 (sys_write)
            0xCD, 0x80,                         // int 0x80
            0x0F, 0xB6, 0x7C, 0x24, 0x5C,       // movzx edi, byte [rsp+92] (age_bracket)
            0xB8, 0x02, 0x00, 0x00, 0x00,       // mov eax, 2 (sys_exit)
            0xCD, 0x80,                         // int 0x80
            0xEB, 0xFE,                         // jmp $
            'R','i','n','g',' ','3',' ','a','g','e','c','h','e','c','k','.','t','e','x','e',':',' ',
            'O','S',' ','A','g','e',' ','A','P','I',' ','i','n','t','8','0',' ','O','K','\n','\0'
        };
        texe::Header ahdr{};
        ahdr.magic = texe::kTexeMagic;
        ahdr.version = texe::kTexeVersion1;
        ahdr.header_size = sizeof(texe::Header);
        ahdr.subsystem = texe::Subsystem::UserApp;
        ahdr.flags = static_cast<uint32_t>(texe::ImageFlags::UserMode);
        ahdr.entry_offset = 0;
        ahdr.code_offset = sizeof(texe::Header);
        ahdr.code_size = sizeof(kAgeCheckCode);
        ahdr.bss_size = 0;
        ahdr.stack_reserve = 16384;
        fs::FileHandle* ah = nullptr;
        if (fs::open(vol, "/Programs/agecheck.texe",
                     fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &ah) == fs::Status::Ok) {
            size_t aw = 0;
            (void)fs::write(vol, ah, sizeof(ahdr), &ahdr, &aw);
            (void)fs::write(vol, ah, sizeof(kAgeCheckCode), kAgeCheckCode, &aw);
            (void)fs::close(vol, ah);
        }
    }
    // Minimal real Windows PE32+ (AMD64) executable demo (/Programs/hello_win.exe)
    {
        uint8_t pe_img[1024]{};
        // DOS Header: 'MZ', e_lfanew = 0x40
        pe_img[0] = 'M'; pe_img[1] = 'Z';
        pe_img[0x3C] = 0x40;
        // 'PE\0\0'
        pe_img[0x40] = 'P'; pe_img[0x41] = 'E';
        // COFF Header (0x44): Machine=0x8664, Sections=1, OptSize=240, Char=0x0022
        pe_img[0x44] = 0x64; pe_img[0x45] = 0x86;
        pe_img[0x46] = 0x01;
        pe_img[0x54] = 0xF0;
        pe_img[0x56] = 0x22;
        // OptionalHeader64 (0x58): Magic=0x020B, Entry=0x1000, ImageBase=0x400000
        pe_img[0x58] = 0x0B; pe_img[0x59] = 0x02;
        pe_img[0x69] = 0x10; // Entry RVA 0x00001000 (0x68..0x6B -> 0x69=0x10)
        pe_img[0x72] = 0x40; // ImageBase 0x00400000 (0x70..0x77)
        pe_img[0x79] = 0x10; // SectionAlignment 0x1000 (0x78)
        pe_img[0x7D] = 0x02; // FileAlignment 0x0200 (0x7C)
        pe_img[0x91] = 0x20; // SizeOfImage 0x2000 (0x90)
        pe_img[0x95] = 0x02; // SizeOfHeaders 0x0200 (0x94)
        pe_img[0x9C] = 0x03; // Subsystem CUI (0x9C)
        pe_img[0xC4] = 0x10; // NumberOfRvaAndSizes = 16 (0xC4)
        // DataDirectory[1] Import RVA = 0x1100 (0xC8 + 8 = 0xD0)
        pe_img[0xD0] = 0x00; pe_img[0xD1] = 0x11;
        pe_img[0xD4] = 0x28; // Size = 40
        // Section[0] '.text' at 0x148: VSize=0x200, VAddr=0x1000, RawSz=0x200, RawPtr=0x200
        pe_img[0x148] = '.'; pe_img[0x149] = 't'; pe_img[0x14A] = 'e'; pe_img[0x14B] = 'x'; pe_img[0x14C] = 't';
        pe_img[0x151] = 0x02; // VirtualSize 0x200
        pe_img[0x155] = 0x10; // VirtualAddress 0x1000
        pe_img[0x159] = 0x02; // SizeOfRawData 0x200
        pe_img[0x15D] = 0x02; // PointerToRawData 0x200
        pe_img[0x16C] = 0x20; pe_img[0x16F] = 0x60;
        // Win64 Code at raw 0x200 (RVA 0x1000)
        static constexpr uint8_t kWinCode[] = {
            0x48, 0x83, 0xEC, 0x28,
            0xB9, 0x01, 0x00, 0x00, 0x00,
            0x48, 0x8D, 0x15, 0x40, 0x00, 0x00, 0x00,
            0x41, 0xB8, 0x25, 0x00, 0x00, 0x00,
            0x45, 0x31, 0xC9,
            0xFF, 0x15, 0x21, 0x01, 0x00, 0x00,
            0x31, 0xC9,
            0xFF, 0x15, 0x21, 0x01, 0x00, 0x00,
            0xEB, 0xFE
        };
        for (size_t i = 0; i < sizeof(kWinCode); ++i) pe_img[0x200 + i] = kWinCode[i];
        static constexpr char kWinMsg[] = "PE32+ Win64 .exe Ring 3 WriteConsole\n";
        for (size_t i = 0; kWinMsg[i] != '\0'; ++i) pe_img[0x250 + i] = static_cast<uint8_t>(kWinMsg[i]);
        // Import Descriptor at raw 0x300 (RVA 0x1100): Name=0x1160, FirstThunk=0x1140
        pe_img[0x30C] = 0x60; pe_img[0x30D] = 0x11;
        pe_img[0x310] = 0x40; pe_img[0x311] = 0x11;
        // IAT at raw 0x340 (RVA 0x1140)
        pe_img[0x340] = 0x70; pe_img[0x341] = 0x11;
        pe_img[0x348] = 0x82; pe_img[0x349] = 0x11;
        static constexpr char kDll[] = "KERNEL32.dll";
        for (size_t i = 0; kDll[i] != '\0'; ++i) pe_img[0x360 + i] = static_cast<uint8_t>(kDll[i]);
        static constexpr char kImp1[] = "WriteConsoleA";
        for (size_t i = 0; kImp1[i] != '\0'; ++i) pe_img[0x372 + i] = static_cast<uint8_t>(kImp1[i]);
        static constexpr char kImp2[] = "ExitProcess";
        for (size_t i = 0; kImp2[i] != '\0'; ++i) pe_img[0x384 + i] = static_cast<uint8_t>(kImp2[i]);

        fs::FileHandle* eh = nullptr;
        if (fs::open(vol, "/Programs/hello_win.exe",
                     fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &eh) == fs::Status::Ok) {
            size_t ew = 0;
            (void)fs::write(vol, eh, sizeof(pe_img), pe_img, &ew);
            (void)fs::close(vol, eh);
        }
    }
    (void)fs::sync(vol);
}

void create_user_profile_dirs(fs::Volume* vol, const char* username) {
    const fs::FileRecord* users_dir = fs::find(vol, "Users");
    if (!users_dir || !username || username[0] == '\0') return;
    if (fs::find_child(vol, users_dir->inode, username) == nullptr) {
        (void)fs::create_owned(vol, users_dir->inode, username, 0, true, false, 1, users::kGroupAdmins);
    }
    const fs::FileRecord* home = fs::find_child(vol, users_dir->inode, username);
    if (home) {
        auto mk = [&](const char* d) {
            if (fs::find_child(vol, home->inode, d) == nullptr) {
                (void)fs::create_directory(vol, home->inode, d, 1, users::kGroupAdmins);
            }
        };
        mk("Desktop"); mk("Documents"); mk("Downloads"); mk("Music"); mk("Pictures"); mk("Videos");
        (void)fs::sync(vol);
    }
}

void print_drive_table(const DriveProbe probes[kMaxInstallTargets], size_t count) {
    if (count == 0) {
        console_write_line("  No internal Hard Drives, SSDs, or eMMC detected.");
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const auto& p = probes[i];
        console_write("  ["); console_write_dec(i); console_write("] ");
        console_write(p.device->info().name);
        console_write("  (");
        console_write_dec(p.device->info().total_bytes() / (1024 * 1024));
        console_write(" MiB)  ");
        if (p.has_tristos) {
            console_write("[Installed: TristOS ");
            console_write(p.detected_version);
            console_write(p.legacy_offset_zero ? " @LBA0]" : " @LBA512]");
        } else if (p.has_ntfs) {
            console_write("[Windows NTFS: ");
            console_write(p.ntfs_label[0] ? p.ntfs_label : "NTFS");
            console_write("]");
        } else {
            console_write("[Unformatted / No TristOS]");
        }
        console_write_line("");
    }
}

void do_fresh_install(const DriveProbe probes[kMaxInstallTargets], size_t count) {
    if (count == 0) {
        console_write_line("No internal HDD/SSD/eMMC detected. Attach a target drive and try again.");
        return;
    }
    console_write_line("");
    console_write_line("=== Fresh Install TristOS onto Hard Drive / SSD ===");
    print_drive_table(probes, count);
    console_write("Select drive index (0.."); console_write_dec(count - 1); console_write(") or Enter to cancel: ");
    char sel[8]{};
    console_read_line(sel, sizeof(sel));
    if (sel[0] < '0' || sel[0] > '9') return;
    const size_t idx = static_cast<size_t>(sel[0] - '0');
    if (idx >= count) {
        console_write_line("Invalid drive selection.");
        return;
    }

    storage::BlockDevice* target = probes[idx].device;
    const bool has_uefi_imgs = uefi_esp_images_ready();
    console_write_line("");
    console_write_line("Partitioning mode for target drive:");
    if (has_uefi_imgs) {
        console_write_line("  [U] Automatic UEFI GPT (FAT32 ESP BOOTX64.EFI+KERNEL.BIN + TristFS T:) (Recommended)");
    }
    console_write_line("  [A] Automatic Legacy MBR (1 MiB boot/kernel + Partition 1 T: Active)");
    console_write_line("  [M] Manual Partition Manager (DiskPart: create/delete/size partitions)");
    console_write(has_uefi_imgs ? "mode [U/A/M]> " : "mode [A/M]> ");
    char pmode[8]{};
    console_read_line(pmode, sizeof(pmode));

    uint64_t install_offset_bytes = partitions::kDefaultBootReserveSectors * 512ULL;
    uint8_t chosen_slot = 0;
    bool use_gpt_uefi = false;

    if (has_uefi_imgs && (pmode[0] == 'u' || pmode[0] == 'U' || pmode[0] == '\0')) {
        use_gpt_uefi = true;
        console_write("WARNING: This will write a fresh GPT partition table on ");
        console_write(target->info().name);
        console_write_line(" (ESP + T:).");
        console_write("Type YES to install: ");
        char confirm[16]{};
        console_read_line(confirm, sizeof(confirm));
        if (!cstr_eq(confirm, "YES")) {
            console_write_line("Installation cancelled.");
            return;
        }

        uint64_t esp_lba = 0, tr_lba = 0, tr_secs = 0;
        console_write_line("  [1/4] Creating GPT partition layout (ESP + TristFS T:)...");
        if (partitions::create_gpt_dual_layout(target, 0, &esp_lba, &tr_lba, &tr_secs) != partitions::Status::Ok ||
            tr_lba <= esp_lba) {
            console_write_line("ERROR: Failed creating GPT layout.");
            return;
        }
        const uint64_t esp_secs = tr_lba - esp_lba;
        console_write_line("  [2/4] Formatting FAT32 ESP & writing /EFI/BOOT/BOOTX64.EFI + KERNEL.BIN...");
        if (!uefi_esp::format_and_populate(target, esp_lba, esp_secs,
                                           g_uefi_efi_ptr, g_uefi_efi_size,
                                           g_uefi_kernel_ptr, g_uefi_kernel_size)) {
            console_write_line("ERROR: Failed populating UEFI EFI System Partition.");
            return;
        }
        install_offset_bytes = tr_lba * 512ULL;
    } else if (pmode[0] == 'm' || pmode[0] == 'M') {
        partitions::run_diskpart_cli();
        partitions::MbrSector mbr{};
        if (partitions::read_mbr(target, &mbr) != partitions::Status::Ok) {
            console_write_line("No MBR found after DiskPart; aborting install.");
            return;
        }
        console_write("Install TristOS into MBR Partition (1..4): ");
        char psel[8]{};
        console_read_line(psel, sizeof(psel));
        if (psel[0] < '1' || psel[0] > '4') {
            console_write_line("Invalid partition slot.");
            return;
        }
        chosen_slot = static_cast<uint8_t>(psel[0] - '1');
        if (mbr.entries[chosen_slot].type == partitions::kTypeEmpty || mbr.entries[chosen_slot].sector_count < 2048) {
            console_write_line("Selected partition is empty or < 1 MiB.");
            return;
        }
        if (mbr.entries[chosen_slot].start_lba < 512) {
            console_write_line("Selected partition overlaps boot/kernel sectors (LBA < 512).");
            return;
        }
        (void)partitions::set_active_partition(target, chosen_slot);
        install_offset_bytes = static_cast<uint64_t>(mbr.entries[chosen_slot].start_lba) * 512ULL;
    } else {
        console_write("WARNING: This will write a fresh MBR partition table on ");
        console_write(target->info().name);
        console_write_line(" and format Partition 1 as T:.");
        console_write("Type YES to install: ");
        char confirm[16]{};
        console_read_line(confirm, sizeof(confirm));
        if (!cstr_eq(confirm, "YES")) {
            console_write_line("Installation cancelled.");
            return;
        }

        if (partitions::init_blank_mbr(target, false) != partitions::Status::Ok) {
            console_write_line("ERROR: Failed initializing MBR partition table.");
            return;
        }
        const uint64_t part_sectors = target->info().block_count - partitions::kDefaultBootReserveSectors;
        if (partitions::create_mbr_partition(target, 0, partitions::kTypeNtfsTristFs,
                                             partitions::kDefaultBootReserveSectors, part_sectors, true) != partitions::Status::Ok) {
            console_write_line("ERROR: Failed creating Partition 1.");
            return;
        }
        install_offset_bytes = partitions::kDefaultBootReserveSectors * 512ULL;
    }

    if (!use_gpt_uefi) {
        if (!write_boot_sectors_to_disk(target)) {
            console_write_line("ERROR: Failed writing bootloader/kernel to disk.");
            return;
        }
    } else {
        console_write_line("  [3/4] UEFI GPT protective MBR active (skipping legacy LBA 1..400 overwrite).");
    }

    console_write_line("  [4/4] Formatting T: (TristFS) and installing system files...");
    static fs::Volume inst_vol;
    if (fs::format(&inst_vol, target, install_offset_bytes) != fs::Status::Ok) {
        console_write_line("ERROR: Failed formatting target partition.");
        return;
    }
    populate_system_tree(&inst_vol);
    (void)write_install_cfg(&inst_vol, nullptr);

    static users::UserDatabase new_db;
    users::initialize(&new_db);
    users::run_oobe(&new_db);
    (void)users::save_database(&inst_vol, &new_db);
    for (uint32_t i = 1; i < users::kMaxUsers; ++i) {
        if (new_db.accounts[i].enabled && !new_db.accounts[i].hidden) {
            create_user_profile_dirs(&inst_vol, new_db.accounts[i].name);
            break;
        }
    }
    (void)fs::unmount(&inst_vol);

    console_write_line("");
    console_write("Installation complete on ");
    console_write(target->info().name);
    console_write_line("! Remove the USB/DVD media.");
    console_write("Press [R] to reboot now, or Enter to return to Lite Mode: ");
    char after[8]{};
    console_read_line(after, sizeof(after));
    if (after[0] == 'r' || after[0] == 'R') {
        reboot_pc();
    }
}

void do_upgrade_install(const DriveProbe probes[kMaxInstallTargets], size_t count) {
    size_t install_indices[kMaxInstallTargets]{};
    size_t found = 0;
    for (size_t i = 0; i < count; ++i) {
        if (probes[i].has_tristos) install_indices[found++] = i;
    }
    if (found == 0) {
        console_write_line("No existing TristOS installation found on internal drives.");
        return;
    }

    console_write_line("");
    console_write_line("=== Update / Upgrade Existing TristOS Installation ===");
    for (size_t i = 0; i < found; ++i) {
        const auto& p = probes[install_indices[i]];
        console_write("  ["); console_write_dec(i); console_write("] ");
        console_write(p.device->info().name);
        console_write("  Installed="); console_write(p.detected_version);
        console_write(" -> Target="); console_write(version::kVersion);
        console_write(p.has_users_db ? "  [User accounts preserved]" : "");
        console_write_line("");
    }
    console_write("Select installation index or Enter to cancel: ");
    char sel[8]{};
    console_read_line(sel, sizeof(sel));
    if (sel[0] < '0' || sel[0] > '9') return;
    const size_t pick = static_cast<size_t>(sel[0] - '0');
    if (pick >= found) {
        console_write_line("Invalid selection.");
        return;
    }

    const DriveProbe& dp = probes[install_indices[pick]];
    console_write("Upgrading ");
    console_write(dp.device->info().name);
    console_write(" from ");
    console_write(dp.detected_version);
    console_write(" to ");
    console_write_line(version::kVersion);

    partitions::MbrSector upg_mbr{};
    const bool is_gpt = (partitions::read_mbr(dp.device, &upg_mbr) == partitions::Status::Ok &&
                         partitions::is_gpt_protective_mbr(upg_mbr));
    if (is_gpt) {
        if (uefi_esp_images_ready()) {
            partitions::GptPartitionInfo gpt[4]{};
            size_t gcnt = 0;
            if (partitions::read_gpt_partitions(dp.device, gpt, 4, &gcnt) == partitions::Status::Ok && gcnt >= 1) {
                console_write_line("Updating UEFI GPT EFI System Partition (BOOTX64.EFI + KERNEL.BIN)...");
                (void)uefi_esp::format_and_populate(dp.device, gpt[0].first_lba, gpt[0].sector_count(),
                                                    g_uefi_efi_ptr, g_uefi_efi_size,
                                                    g_uefi_kernel_ptr, g_uefi_kernel_size);
            }
        }
    } else if (dp.legacy_offset_zero) {
        console_write_line("Note: Legacy LBA-0 volume detected; updating system files & config in-place without overwriting LBA 0.");
    } else {
        if (!write_boot_sectors_to_disk(dp.device)) {
            console_write_line("ERROR: Failed updating bootloader/kernel sectors.");
            return;
        }
    }

    static fs::Volume upg_vol;
    if (fs::mount(&upg_vol, dp.device) != fs::Status::Ok) {
        console_write_line("ERROR: Failed mounting target TristFS volume.");
        return;
    }
    ensure_system_entries(&upg_vol);
    (void)write_install_cfg(&upg_vol, dp.detected_version);
    (void)fs::unmount(&upg_vol);

    console_write_line("Upgrade complete! User profiles, settings, and data were preserved.");
    console_write("Press [R] to reboot into upgraded TristOS, or Enter to return: ");
    char after[8]{};
    console_read_line(after, sizeof(after));
    if (after[0] == 'r' || after[0] == 'R') {
        reboot_pc();
    }
}

} // namespace

void capture_boot_images(uint64_t boot_info_ptr) {
    g_uefi_boot = false;
    g_uefi_efi_ptr = nullptr;
    g_uefi_efi_size = 0;
    g_uefi_kernel_ptr = nullptr;
    g_uefi_kernel_size = 0;
    if (boot_info_ptr == 0) return;

    const auto* bi = reinterpret_cast<const trist::uefi::BootInfo*>(boot_info_ptr);
    if (bi->magic != trist::uefi::kBootInfoMagic) return;
    g_uefi_boot = true;
    if (bi->efi_loader_addr != 0 && bi->efi_loader_size > 0) {
        g_uefi_efi_ptr = reinterpret_cast<const uint8_t*>(bi->efi_loader_addr);
        g_uefi_efi_size = static_cast<size_t>(bi->efi_loader_size);
    }
    if (bi->kernel_file_addr != 0 && bi->kernel_size > 0) {
        g_uefi_kernel_ptr = reinterpret_cast<const uint8_t*>(bi->kernel_file_addr);
        g_uefi_kernel_size = static_cast<size_t>(bi->kernel_size);
    }
}

bool uefi_esp_images_ready() {
    return g_uefi_boot && g_uefi_efi_ptr != nullptr && g_uefi_efi_size > 0 &&
           g_uefi_kernel_ptr != nullptr && g_uefi_kernel_size > 0;
}

bool is_lite_mode_boot() {
    const uint8_t force_lite = *reinterpret_cast<const volatile uint8_t*>(0x7BFD);
    if (force_lite == 1) return true;

    const uint8_t boot_drive = *reinterpret_cast<const volatile uint8_t*>(0x7BFE);
    // El Torito CD/DVD ISO boot uses drive >= 0xE0 (or BIOS non-0x80 removable media)
    if (boot_drive >= 0xE0u) {
        return true;
    }

    // If booted from USB flash drive (0x80) on a PC where no internal drive has an installed TristOS yet:
    DriveProbe probes[kMaxInstallTargets]{};
    const size_t n = scan_internal_drives(probes);
    for (size_t i = 0; i < n; ++i) {
        if (probes[i].has_tristos) {
            return false;
        }
    }
    return true;
}

bool running_in_lite_mode() {
    return g_lite_mode_active;
}

void set_lite_mode_active(bool active) {
    g_lite_mode_active = active;
}

size_t scan_internal_drives(DriveProbe out[kMaxInstallTargets]) {
    size_t found = 0;
    const size_t total = storage::device_count();
    for (size_t i = 0; i < total && found < kMaxInstallTargets; ++i) {
        storage::BlockDevice* dev = storage::get_device_by_index(i);
        if (!dev) continue;
        if (dev->info().kind == storage::DeviceKind::RamDisk ||
            dev->info().kind == storage::DeviceKind::InitrdImage ||
            storage::has_flag(dev->info().flags, storage::DeviceFlags::Removable)) {
            continue;
        }
        DriveProbe& dp = out[found++];
        dp = DriveProbe{};
        dp.device = dev;

        static fs::Volume probe_vol;
        if (fs::mount(&probe_vol, dev) == fs::Status::Ok) {
            dp.has_tristos = true;
            dp.legacy_offset_zero = (probe_vol.base_offset == 0);
            dp.record_count = probe_vol.record_count;
            dp.has_users_db = (fs::find_path(&probe_vol, "/TristOS/Config/users.db") != nullptr);
            bool inst_flag = false;
            if (!read_install_cfg(&probe_vol, dp.detected_version, sizeof(dp.detected_version), &inst_flag)) {
                cstr_copy(dp.detected_version, sizeof(dp.detected_version), "3.x (Legacy)");
            }
            (void)fs::unmount(&probe_vol);
        }

        ntfs::PartitionProbe ntfs_list[ntfs::kMaxProbeTargets]{};
        const size_t n_ntfs = ntfs::scan_partitions(ntfs_list);
        for (size_t k = 0; k < n_ntfs; ++k) {
            if (ntfs_list[k].device == dev) {
                dp.has_ntfs = true;
                cstr_copy(dp.ntfs_label, sizeof(dp.ntfs_label), ntfs_list[k].info.label);
                break;
            }
        }
    }
    return found;
}

void write_ring3_sysprobe(fs::Volume* vol) {
    if (!vol || !vol->mounted) return;
    static constexpr uint8_t kCode[] = {
        0x48, 0x8D, 0x3D, 0x17, 0x00, 0x00, 0x00,
        0xBE, 0x2A, 0x00, 0x00, 0x00,
        0xB8, 0x01, 0x00, 0x00, 0x00,
        0xCD, 0x80,
        0x31, 0xFF,
        0xB8, 0x02, 0x00, 0x00, 0x00,
        0xCD, 0x80,
        0xEB, 0xFE,
        'R','i','n','g',' ','3',' ','s','y','s','p','r','o','b','e','.','t','e','x','e',':',' ',
        'i','n','t',' ','0','x','8','0',' ','s','y','s','c','a','l','l',' ','O','K','\n'
    };

    texe::Header hdr{};
    hdr.magic = texe::kTexeMagic;
    hdr.version = texe::kTexeVersion1;
    hdr.header_size = sizeof(texe::Header);
    hdr.subsystem = texe::Subsystem::UserApp;
    hdr.flags = static_cast<uint32_t>(texe::ImageFlags::UserMode);
    hdr.entry_offset = 0;
    hdr.code_offset = sizeof(texe::Header);
    hdr.code_size = sizeof(kCode);
    hdr.bss_size = 0;
    hdr.stack_reserve = 16384;

    fs::FileHandle* h = nullptr;
    if (fs::open(vol, "/Programs/sysprobe.texe",
                 fs::OpenFlags::Write | fs::OpenFlags::Create | fs::OpenFlags::Truncate, &h) == fs::Status::Ok) {
        size_t w = 0;
        (void)fs::write(vol, h, sizeof(hdr), &hdr, &w);
        (void)fs::write(vol, h, sizeof(kCode), kCode, &w);
        (void)fs::close(vol, h);
    }
}

void populate_system_tree(fs::Volume* vol) {
    ensure_system_entries(vol);
}

bool run_lite_mode_wizard() {
    g_lite_mode_active = true;
    for (;;) {
        DriveProbe probes[kMaxInstallTargets]{};
        const size_t count = scan_internal_drives(probes);
        bool any_existing = false;
        for (size_t i = 0; i < count; ++i) {
            if (probes[i].has_tristos) any_existing = true;
        }

        console_write_line("");
        console_write_line("==================================================================");
        console_write("  TristOS ");
        console_write(version::kVersion);
        console_write_line(" - LITE MODE (USB / DVD Live & Setup)");
        console_write_line("==================================================================");
        console_write_line("Detected internal Hard Drives / SSDs:");
        print_drive_table(probes, count);
        console_write_line("");
        console_write_line("  [1] Install TristOS onto an internal Hard Drive / SSD");
        if (any_existing) {
            console_write_line("  [2] Update / Upgrade existing TristOS installation on drive");
        } else {
            console_write_line("  [2] Update existing TristOS (none detected on internal drives)");
        }
        console_write_line("  [3] Try TristOS in Lite Mode (RAMDisk Desktop & Shell)");
        console_write_line("  [4] Reboot PC");
        console_write("setup> ");

        char choice[8]{};
        console_read_line(choice, sizeof(choice));
        if (choice[0] == '1') {
            do_fresh_install(probes, count);
        } else if (choice[0] == '2') {
            do_upgrade_install(probes, count);
        } else if (choice[0] == '3') {
            services::log_event("setup", services::EventSeverity::Info, "Continuing in Lite Mode (RAMDisk)");
            return true;
        } else if (choice[0] == '4') {
            reboot_pc();
        } else {
            console_write_line("Choose 1, 2, 3, or 4.");
        }
    }
}

void run_setup_wizard() {
    (void)run_lite_mode_wizard();
}

} // namespace trist::installer
