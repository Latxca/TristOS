# TristOS v3.8

**TristOS Proprietary Source-Available License**  
Copyright (c) 2026 Aaron Sumler. All Rights Reserved.

TristOS v3.8 is a freestanding 64-bit (`x86_64`) operating system featuring a Windows NT 5.1-inspired command-line and system utility environment (`tristcmd` / `tristexplorer.texe`), `.texe` application execution, ChaCha20-256 encryption and integrity signature verification, and dual-mode boot support for both legacy BIOS and UEFI with Secure Boot enforcement.

---

## What's New in v3.8

* **UEFI Bootloader & `BootInfo` Handoff (`boot/efi/`):** Added a native `x86_64` UEFI bootloader (`BOOTX64.EFI`) packaged inside a FAT EFI System Partition image (`efiboot.img`) on `tristos.iso`. It queries UEFI firmware state, retrieves the memory map, calls `ExitBootServices`, and passes a `Trist::uefi::BootInfo` structure via `RDI` (System V ABI) to `_start` while preserving legacy BIOS compatibility.
* **UEFI Secure Boot & Signature Policy Enforcement (`kernel/uefi.hpp`, `kernel/uefi.cpp`):** Reads UEFI `SecureBoot` and `SetupMode` variables via `RuntimeServices->GetVariable` and enforces signature verification policies (`enforce_image_policy` and `verify_fs_image_signature` hooked to `Trist::fs::verify_signature`) prior to launching images.
* **Expanded 128 KiB (256-Sector) Kernel Budget:** Raised the `kernel.bin` cap and padding size to `131072` bytes (`256` 512-byte sectors) and updated `boot/stage2.asm` to read the kernel in two `128`-sector BIOS `INT 13h AH=42h` chunks (`0x1000:0x0000` and `0x2000:0x0000`) before copying into long mode (`0x100000`).
* **NT 5.1-Style Shell & `.texe` Invoker:** Integrated `tristcmd` command parity (`dir`, `cd`, `md`, `rd`, `type`, `copy`, `del`, `ren`, `tree`, `cls`, `echo`, `color`, `prompt`, `set`, and more) alongside `.texe` invocation and version/license diagnostics.
* **80x25 VGA Console & Taskbar:** Scrollable 24-row console (`rows 0–23`) with configurable color attributes, a persistent row-24 taskbar, and real-time clock status updates.

---

## Boot Architecture

TristOS v3.8 supports booting via two complementary paths embedded into `build/tristos.iso`:

1. **Legacy BIOS Path (`boot.img`):**
   * `boot/boot.asm` (MBR, 512 bytes) detects recovery mode keys, sets up the stack, and loads `stage2.asm` (`16` sectors) via `INT 13h AH=42h`.
   * `boot/stage2.asm` (`8192` bytes) provides the recovery/diagnostics menu, reads `256` kernel sectors in two `128`-sector `INT 13h` chunks, gathers `E820` memory map and disk info, transitions to protected and 64-bit long mode, and jumps to `0x100000`.
2. **UEFI Path (`efiboot.img` -> `EFI/BOOT/BOOTX64.EFI`):**
   * `boot/efi/efi_main.cpp` and `boot/efi/uefi_boot.hpp` query `SecureBoot` and `SetupMode`, evaluate image integrity policies, collect memory map details, exit boot services, and hand off `Trist::uefi::BootInfo` to `_start(const Trist::uefi::BootInfo* boot_info)`.

---

## Building and Running

### Prerequisites

* `nasm`, `g++` (`x86_64-elf` or freestanding `g++`), `ld`, `objcopy`, `xorriso`, `qemu-system-x86_64`, `python3`
* For UEFI (`BOOTX64.EFI` and `efiboot.img`): `x86_64-w64-mingw32-g++`, `mkfs.vfat`, `mtools` (`mmd`, `mcopy`), and an OVMF firmware image (`OVMF.fd`) for QEMU UEFI testing.

### Build Commands

```bash
# Build BIOS + UEFI bootable ISO (build/tristos.iso)
make

# Run ISO in QEMU (BIOS)
make run

# Run ISO in QEMU with OVMF (UEFI)
make run-uefi

# Run headless QEMU smoke test
make smoke-test

# Generate SHA-256 checksums
make checksum

# Clean build artifacts
make clean
```

---

## Licensing

TristOS v3.8 is distributed under the **TristOS Proprietary Source-Available License** (Copyright (c) 2026 Aaron Sumler. All Rights Reserved). Runtime version and license metadata are available directly inside the system via `Trist::version` and shell commands.
