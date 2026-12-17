# TristOS 4.1

TristOS is a freestanding x86-64 operating-system project written in **C++17**, **C11**, **NASM Assembly**, **`#![no_std]` Rust**, and **C# (.NET 8 SDK)** tooling.

**Copyright (c) 2026 Aaron Sumler**  
**License:** TristOS Proprietary Source-Available License  
See [`LICENSE`](LICENSE) for the complete terms and [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md) + [`licenses/`](licenses/) for third-party open-source licenses.

## What is new in 4.1

TristOS 4.1 builds on 4.0 with full UEFI GPT+FAT32 ESP disk installation, native NTFS 3.x support, HP Stream 14-cb1xx laptop drivers, C11 + Rust crypto/runtime modules, C# USB/NTFS/Texe SDK tools, and 8 new interactive applications:

- **UEFI `AllocatePages` Staging & Bootable GPT/FAT32 ESP Installer (`efi_main.cpp`, `partitions.cpp`, `uefi_esp.cpp`, `setup.texe`)**: Safely stages `KERNEL.BIN` + `BOOTX64.EFI` via UEFI `AllocatePages` and installs a dual-partition GPT + FAT32 ESP + TristFS `T:` layout directly onto internal eMMC/SSD/HDD drives.
- **8 New TristOS 4.1 Apps (`apps41.cpp`, `apps/*.texe`) & 2-Page Start Menu (`ui.cpp`)**:
  - `paint.texe` (`PAINT`) — 32×10 interactive ASCII/pixel drawing studio with `T:` export
  - `devmgr.texe` (`DEVMGR`) — Live PCI, HP Stream 14, eMMC/SDHCI, xHCI, UHD 600, Wi-Fi 5, HDA & battery tree
  - `music.texe` (`MUSIC`) — Chiptune sequencer & Intel HDA speaker/mic cutoff studio
  - `hexedit.texe` (`HEX`) — `T:` file and raw disk LBA sector hex inspector with C11 CRC32/Adler32
  - `nettools.texe` (`NETTOOLS`) — ARP, DHCP, Wi-Fi 5, and Network Safety DDoS/worm diagnostics
  - `hashutil.texe` (`HASH`) — Rust/C++ SHA-256, HMAC-SHA256, Base64, FNV-1a + C11 CRC32/RLE suite
  - `clockapp.texe` (`TIMER`) — World clock, PIT millisecond stopwatch & audible countdown timer
  - `games.texe` (`GAMES`) — Arcade with Grid Snake, Number Guess, and Reaction Test (C11 xorshift64)
- **C11 Freestanding Runtime (`kernel/c_runtime.c`) & Expanded Rust Codecs (`rust/trist_codecs/src/lib.rs`)**: Added HMAC-SHA256, Base64 encode/decode, FNV-1a-64, CRC32, Adler32, RLE compression, xorshift64 PRNG, and hex formatting.
- **C# `TristStudio` 4.1 (`tools/TristStudio/Program.cs`)**: Added `inspect-texe`, `inspect-ntfs`, `mkusb-esp`, `sha256`, `gen-store`, `gen-ota`, and `serve` (self-hosted HTTP server for Trist Store & OTA repos).
- **Trist Store (`store.texe`, `STORE`) & Over-the-Air Updates (`otaupdate.texe`, `OTA`, `updated.texe`)**: Browse/sync app & game catalogs from custom self-hosted HTTP servers, verify SHA-256 package digests before writing to `T:\Programs\`, and download, verify, stage, and apply OTA OS kernel/EFI updates onto GPT FAT32 ESP or MBR disks.

- **Dual-Mode Filesystem Security Vault (`BFU` & `AFU` — `security_vault.cpp`, `crypto.cpp`, `fs.cpp`, `locksystem.texe`)**:
  - **Before First Unlock (`BFU`)**: Automatically enforced on every boot, restart, power-off, and explicit purge (`LOCK bfu` / `SECURITY purge`). The 256-bit Filesystem Master Encryption Key (`FMEK`) is zeroized and purged from RAM via volatile memory barriers; encrypted user/program files on `T:` (`/Users/*`, `/ProgramData/*`) return `KeyLocked` until First Unlock.
  - **After First Unlock (`AFU`)**: Password authentication derives a 256-bit KEK (`PBKDF2-HMAC-SHA256`, 4,096 rounds) to verify and unwrap `FMEK` from `/TristOS/Config/keybag.dat` into RAM for transparent offset-aligned `ChaCha20-256` file I/O (`fs::read`/`fs::write`), remaining resident across interactive screen locks so apps keep running.
- **Network Safety (Anti-DDoS & Anti-Worm Auto-Disconnect)**: Per-second packet/SYN/ICMP/UDP/ARP flood detection, port-sweep & SMB/exploit payload inspection, immediate `e1000` & `rtl8822be` Wi-Fi 5 hardware link/RX/TX disconnect, `eventlogd` security alerts, and manual `NETSAFETY reconnect`.
- **HP Stream 14-cb1xx & Laptop Driver Suite**:
  - **UEFI GOP Linear Framebuffer Console (`fb_console`)**: 8×16 font rendering across UEFI `1366×768` displays plus `EFILoad` (`\EFI\TRISTOS\KERNEL.BIN`) and full 4 GB DDR4 UEFI memory-map / SMBIOS parsing.
  - **SDHCI 32 GB eMMC + Full-Size SD Card Reader (`sdhci`)**: Native MMIO host reset, `CMD0/CMD1/CMD8/CMD9/ACMD41` bring-up, `EXT_CSD` geometry, and block R/W registered in `trist::storage` and `setup.texe`.
  - **Intel UHD Graphics 600 (`intel_uhd`)**: Display pipe inspection, DVMT shared-memory reporting, HDMI 1.4 hotplug check, and BLC PWM backlight control (`BRIGHTNESS`).
  - **Realtek RTL8822BE Wi-Fi 5 & Bluetooth 4.2 (`rtl8822be`)**: PCIe Wi-Fi 5 DMA/MAC/RF driver integrated into `trist::net`, `WIFI` command, and Network Safety kill switch.
  - **Intel xHCI USB 3.1 Gen 1 / 2.0 (`xhci`) & HDA Audio (`hda`)**: SuperSpeed/USB 2.0 port detection, Intel HDA `8086:3198` codec discovery, digital-mic privacy cutoff, and stereo/3.5 mm jack status.
  - **ACPI FADT S5 Power, Reboot & 41 Wh Battery (`power`, `hp_stream`)**: Real laptop ACPI `PM1a_CNT_BLK` S5 shutdown, `RESET_REG`/`0xCF9` reboot, Gemini Lake 6 W TDP / thermal MSR readout, and battery/45 W AC telemetry (`HWINFO`, `BATTERY`).
- **Lite Mode USB/DVD Installer & Updater (`setup.texe`)**: Booting from ISO/DVD/USB enters Lite Mode to fresh-install TristOS onto an internal HDD/SSD, upgrade existing installations while preserving `users.db` and `/Users/*`, or run a RAMDisk Live Desktop.
- **Real Disk Installation & Partition Management (`partitions.cpp`, `diskpart`, `diskmgmt.texe`, `setup.texe`)**: MBR partition creation, deletion, active-boot flagging, overlap/bounds checks, TristFS partition formatting, GPT partition inspection, and automatic/manual partitioning during HDD/SSD/eMMC installation (preserving the MBR partition table at LBA 0 bytes `446..509`).
- **Native NTFS Reader & Windows Volume Interop (`ntfs.cpp`, `NTFS` shell command)**: Freestanding NTFS 3.x BPB/MFT/MST/runlist/directory reader supporting MBR, GPT, and raw NTFS volumes (`NTFS scan`, `ls`, `cat`, `copy` to `T:`), automatic `[Windows NTFS]` labeling in `setup.texe`, and `[NTFS (Win)]` display in `diskmgmt.texe`.
- **ACPI BGRT & `tristosbootimg` Boot Splash**: Probes ACPI `BGRT` for an OEM firmware boot logo and falls back to `tristosbootimg` above an animated loading circle when no OEM logo is present.
- **1366×768 Pixel Desktop Compositor, Hardware Cursor & Real Assets (`ui.cpp`, `fb_console.cpp`, `assets/`, `ui_assets.hpp`)**: Double-buffered UEFI GOP pixel desktop with themed wallpaper, clickable desktop icon grid (`k_icon_*`), shadowed draggable windows with clickable `[_]` / `[X]` titlebar buttons, clickable 2-page Start Menu, live Wi-Fi/Battery/NetSafety/RTC taskbar, and `.tcur`/ARGB pointer overlays (`k_cursor_arrow`, `k_cursor_hand`), preserving 80×25 VGA fallback.
- **Unified PS/2 Aux + xHCI USB HID Input (`mouse.cpp`, `xhci.cpp`), Intel HDA PCM DMA (`hda.cpp`), & Live ACPI EC Battery (`power.cpp`)**: IRQ12 PS/2 mouse and USB HID keyboard/mouse polling, CORB/RIRB + Output Stream SD0 BDL 48 kHz stereo PCM tone synthesis for `audio::play_tone()`, and live Embedded Controller (`0x66`/`0x62`) 41 Wh battery + AC telemetry.
- **Ring 3 User SDK & Expanded `int 0x80` Syscalls (`user_sdk.hpp`, `idt.cpp`, `hello_gfx.texe`)**: Added syscalls `8` (`sys_write_file`) and `10..18` (input poll, sleep, graphics rects/text, audio tone, CSPRNG/xorshift64, screen info, mouse state) plus `/Programs/hello_gfx.texe` and `/TristOS/Config/arrow.tcur` provisioned on `T:`.
- **`tristexplorer.texe` Desktop, Taskbar, Window Manager & File Explorer**: Multi-window compositor (full pixel mode under UEFI GOP or 80×25 VGA text fallback) with Start Menu, taskbar tabs, live `T:` file manager, and UIs for Control Panel, Task Manager, Event Viewer, Defender, Backup, Calendar, Contacts, Calculator, and System UI.
- **36 Cooperative Background Services**: Including `clockd`, `netd`, `eventlogd`, `defenderd`, `indexerd`, `storaged`, `notifd`, `clipboardd`, `windowd`, and `sessiond`.
- **x86-64 GDT/TSS, IDT, Preemptive Priority Scheduler, Exception Recovery & Ring 3 Syscalls (`int 0x80`, `pe_loader.cpp`)**: Full Ring 3 `.texe` and Windows **PE32+ (`0x8664`) `.exe`** loader with base relocations, IAT Win32 ABI shim trampolines (`ExitProcess`, `WriteConsoleA`, `WriteFile`, `Sleep`, `GetTickCount`, `VirtualAlloc`, `CreateFileA`, `CloseHandle`, `puts`), CR2 page-fault recovery, and syscalls `1..22`.
- **Persistent Write-Ahead Journal, Durable ACLs & Extended Microsoft NTFS (`fs.cpp`, `ntfs.cpp`)**: 512-byte CRC32 WAL sector with mount-time replay, `/TristOS/Config/acls.db` permission enforcement (`CACLS`), and NTFS `$STANDARD_INFORMATION`, Alternate Data Streams (`path:stream`), `$Bitmap` free-cluster counting, and MST-safe resident writeback.
- **Networking, Dial-Up PPP, TLS 1.3 & HTML/CSS/JS Browser (`tls.cpp`, `web.cpp`, `telephony.cpp`)**: Curve25519 (`X25519`), HKDF-SHA256, ChaCha20-Poly1305 AEAD TLS 1.3 HTTPS client, CSS rule & HTML box-layout engine, recursive-descent JS interpreter, RFC 1661/1662/1332 PPP negotiation over serial, and fixed-point analog telegraph Morse decoding.
- **x86-64 GDT/TSS, IDT, PIC/PIT 100 Hz, PMM, VM & Ring 3 `.texe` Syscalls (`int 0x80`)**.
- **PCI, ATA PIO Disk, Serial COM1, PS/2 Keyboard IRQ1, PC Speaker, and Intel `e1000` + ARP/IPv4/ICMP/UDP/DHCP/DNS/SNTP/TCP/HTTP**.

- A reusable `trist::shell` command interface and `trist::invoker` Texe application registry.
- A browser subsystem with HTTPS URL detection, certificate-trust checks, CSS rule preview, and sandboxed JavaScript execution boundaries.
- A TristOS-native codec abstraction for H.264, H.265, VP8, VP9, and AV1 with I420/NV12 frame formats.
- A generic GPU/IGPU rendering backend with VGA framebuffer drawing and future hardware-acceleration hooks.
- Interactive Texe applications with text UIs instead of startup-only placeholders.
- `calculator.texe`, `webbrowser.texe`, `texteditor.texe`, `pdfviewer.texe`, `office.texe`, `camera.texe`, and `sound.texe` application entry points.
- A hierarchical `T:` filesystem layout with `TristOS`, `Programs`, `ProgramData`, and `Users` trees.
- Windows-style user profile folders, including Desktop, Documents, Downloads, Music, Pictures, Videos, `AppData\Local`, and `AppData\Roaming`.
- The `trist::fsio` block/file I/O layer in `fs_io.cpp` and `fs_io.hpp`.
- File handles, block reads/writes, seeking, file statistics, and filesystem synchronization.
- File ownership, groups, ACLs, protected system files, and integrity-signature verification.
- A generic driver registry for VGA, PS/2, BIOS disk, USB, Wi-Fi, Bluetooth, ATA, networking, camera, and microphone hardware.
- A built-in certificate trust store and `certmgr.texe` manager with TristOS root/system-signing entries and a DevToolsAndStuff development CA entry.
- Camera and microphone privacy cutoffs in Settings, enabled by default.
- Audio input/output service APIs with microphone mute integration, sample-rate state, playback, and capture boundaries.
- Serial modem detection, Hayes dial support, telephone state tracking, and Morse encode/decode support.
- UEFI boot metadata and Secure Boot policy handling alongside the legacy BIOS path.
- Per-process structures, virtual-memory address-space support, Ring 3 context preparation, TSS/task switching, and x86-64 process metadata.
- Twenty-five registered process slots, including networking, device, security, update, wallpaper, language, media, backup, event-log, and application-model services.
- A first-boot setup flow that creates an administrator account, configures storage, and sets the RTC.
- A hidden disabled built-in administrator record and `users`/`admins` permission groups.
- CPU, RAM, storage, SMBIOS motherboard, and generated system-name detection.
- Ctrl+Alt+Delete handling for lock, sign-out, and power-off actions.
- Proprietary TristOS license headers on kernel, boot, driver, and architecture source files.

## Requirements

- NASM
- GNU Make
- A freestanding-capable x86-64 C++ compiler (`g++` or `x86_64-elf-g++`)
- GNU `ld` and `objcopy`
- Python 3
- QEMU (`qemu-system-x86_64`)
- Optional Rust (`cargo` + `rust-src`, `make USE_RUST=1` to link `rust/trist_codecs` instead of the C++ fallback)
- Optional .NET 8 SDK (`dotnet`, `make tools` / `make disk` for C# `tools/TristStudio`)
- Optional UEFI image tools: `xorriso`, `mkfs.vfat`, `mtools`, and an x86-64 EFI compiler

## Build and run

```sh
make
make run
```

The ISO is created at `build/tristos.iso`.

UEFI execution can be attempted with:

```sh
make run-uefi
```

Available validation targets include:

```sh
make smoke-test
make checksum
```

## Boot flow

1. The BIOS boot sector loads the recovery manager using INT 13h extensions. Holding Shift during startup selects the recovery menu; a normal boot continues directly.
2. The second stage enters x86-64 long mode and loads the kernel.
3. The kernel initializes VGA output, hardware information, drivers, processes, services, storage, networking, the filesystem, users, and the application runtime.
4. `systemui.texe`, the taskbar, Explorer, Settings, and the shell provide the initial interactive desktop experience.

The UEFI path supplies boot metadata and Secure Boot state to the kernel through `uefi::BootInfo` when available.

## Filesystem layout

The main system volume is `T:`. The first external volume is assigned `E:` and later devices may use subsequent drive letters.

```text
T:\
├── TristOS\
│   ├── System504\
│   ├── Drivers\
│   ├── Config\
│   ├── Temp\
│   └── Logs\
├── Programs\
├── ProgramData\
│   └── Shared\
└── Users\
    ├── Public\
    └── <Username>\
        ├── Desktop\
        ├── Documents\
        ├── Downloads\
        ├── Music\
        ├── Pictures\
        ├── Videos\
        └── AppData\
            ├── Local\
            └── Roaming\
```

System applications and protected services are stored in `T:\TristOS\System504`. Native applications are stored in `T:\Programs`, shared application data is stored in `T:\ProgramData`, and user-specific data belongs in the user profile.

## Application system

TristOS uses `.texe` as its native application extension. Applications can be launched from the shell with:

```text
START calculator.texe
RUN texteditor.texe
```

The current application registry includes:

- `locksystem.texe` — lock-screen service
- `tristexplorer.texe` — Explorer and shell integration
- `systemui.texe` — desktop and taskbar screen application
- `settings.texe` — system settings and account controls
- `calculator.texe` — interactive calculator
- `webbrowser.texe` — HTTP/HTTPS URL UI with secure-connection status, CSS, and sandboxed JavaScript boundaries
- `texteditor.texe` — line-oriented text editor UI
- `pdfviewer.texe` — PDF viewer UI foundation
- `office.texe` — business workspace foundation
- `camera.texe` — camera preview/capture UI foundation
- `sound.texe` — audio input/output status application
- `certmgr.texe` — certificate and trust-store manager
- `photos.texe` — photo library UI foundation
- `videos.texe` — video library UI foundation with codec and pixel-format reporting
- `telephone.texe` — modem telephone and Morse service
- `defender.texe` — system integrity/antivirus service
- `controlpanel.texe` — control panel
- `backup.texe` — backup utility
- `eventviewer.texe` — event viewer
- `calendar.texe` — calendar
- `contacts.texe` — contacts

`.exe`/DOS-PE image headers are recognized for compatibility, but full PE user-mode execution is not enabled yet. The current registered Texe handlers run through a common entry interface; the VM and PCB work provides the foundation for moving those handlers into isolated Ring 3 processes.

## Shell commands

The current shell supports commands including:

```text
HELP DIR TREE CD MKDIR RMDIR TYPE COPY DEL REN
SET COLOR PROMPT TASKMGR DEFENDER FIREWALL
BROWSER CALC PHOTOS VIDEOS START RUN TELEPHONE
VER LICENSE TIME EXIT
```

`Ctrl+Alt+Delete` opens the lock, sign-out, and power-off menu.

## Security and privacy

- System files are marked protected and checked with integrity signatures.
- Users have owners, groups, and access permissions.
- The OOBE-created account belongs to `admins`.
- The built-in administrator record is hidden and disabled by default.
- Camera and microphone cutoffs are enabled by default.
- Settings exposes independent camera and microphone privacy controls.
- Trist Defender and the firewall service boundaries are present.
- Wi-Fi and Bluetooth profile state can be remembered by their service layer.
- Secure Boot state can be queried through the UEFI runtime metadata path.

## Current limitations

TristOS 4.1 is a freestanding development release, not a production operating system. The following areas still require hardware-specific or persistent implementations:

- Full Ring 3 launch, syscall entry, interrupt/exception recovery, and process scheduling.
- Persistent filesystem journaling, complete Microsoft NTFS compatibility, and durable ACL storage.
- Real USB, camera, microphone, audio, Wi-Fi, Bluetooth, and GPU drivers.
- PPP negotiation for dial-up Internet and analog telegraph decoding.
- Full PE executable loading and user-mode `.exe` compatibility.
- Full TLS handshake/record processing, full HTML/CSS layout engine, full JavaScript engine, and full hardware-accelerated media decode.

The current code provides the interfaces, registries, safety boundaries, and interactive UI foundations for those services.
