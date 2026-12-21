BUILD := build
ISO := $(BUILD)/tristos.iso
CHECKSUMS := $(BUILD)/SHA256SUMS
ISO_SIG := $(CHECKSUMS).sig
SOURCE_CHECKSUMS := CHECKSUMS.sha256
SOURCE_SIG := CHECKSUMS.sha256.sig
ALLOWED_SIGNERS := allowed_signers
SIGNER_ID ?= latxca-tristos
SIGNING_KEY ?= ~/.ssh/id_ed25519
EFI_IMG := $(BUILD)/efiboot.img
EFI_BIN := $(BUILD)/BOOTX64.EFI
EFI_OBJ := $(BUILD)/efi/efi_main.o
UEFI_HELPER_OBJ := $(BUILD)/efi/uefi.o
DISK_IMG := $(BUILD)/tristos_disk.img

NASM ?= nasm
CC ?= gcc
CXX ?= g++
EFI_CXX ?= x86_64-w64-mingw32-g++
LD ?= ld
OBJCOPY ?= objcopy
XORRISO ?= xorriso
QEMU ?= qemu-system-x86_64
SHA256 ?= shasum -a 256
SSH_KEYGEN ?= ssh-keygen
MKFS_VFAT ?= mkfs.vfat
MMD ?= mmd
MCOPY ?= mcopy
CARGO ?= cargo
DOTNET ?= dotnet

# Set USE_RUST=1 (or auto-detected when cargo is available with rust-src) to link Rust trist_codecs
USE_RUST ?= 0
RUST_LIB := rust/trist_codecs/target/x86_64-tristos/release/libtrist_codecs.a

CFLAGS := -std=c11 -ffreestanding -fno-stack-protector -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel -Iboot/efi
CXXFLAGS := -std=c++17 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel -Iboot/efi
EFI_CXXFLAGS := -std=c++17 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel -Iboot/efi
EFI_LDFLAGS := -nostdlib -Wl,--subsystem,10 -e efi_main
LDFLAGS := -nostdlib -T kernel/linker.ld

# 768 sectors = 393216 bytes (matches KERNEL_TOTAL_SECTORS in boot/stage2.asm)
KERNEL_MAX_BYTES := 393216

KERNEL_OBJECTS := \
	$(BUILD)/main.o \
	$(BUILD)/apps41.o \
	$(BUILD)/c_runtime.o \
	$(BUILD)/boot_logo.o \
	$(BUILD)/crypto.o \
	$(BUILD)/cursor.o \
	$(BUILD)/fs.o \
	$(BUILD)/installer.o \
	$(BUILD)/invoker.o \
	$(BUILD)/shell.o \
	$(BUILD)/cmdhost.o \
	$(BUILD)/version.o \
	$(BUILD)/net.o \
	$(BUILD)/ntfs.o \
	$(BUILD)/partitions.o \
	$(BUILD)/pcb.o \
	$(BUILD)/pe_loader.o \
	$(BUILD)/pmm.o \
	$(BUILD)/texe.o \
	$(BUILD)/tls.o \
	$(BUILD)/vm.o \
	$(BUILD)/clock.o \
	$(BUILD)/users.o \
	$(BUILD)/settings.o \
	$(BUILD)/storage.o \
	$(BUILD)/store_ota.o \
	$(BUILD)/devices.o \
	$(BUILD)/audio.o \
	$(BUILD)/certs.o \
	$(BUILD)/web.o \
	$(BUILD)/video.o \
	$(BUILD)/media.o \
	$(BUILD)/hardware.o \
	$(BUILD)/drivers.o \
	$(BUILD)/processes.o \
	$(BUILD)/services.o \
	$(BUILD)/security_vault.o \
	$(BUILD)/telephony.o \
	$(BUILD)/api.o \
	$(BUILD)/fs_io.o \
	$(BUILD)/uefi.o \
	$(BUILD)/uefi_esp.o \
	$(BUILD)/ui.o \
	$(BUILD)/panic.o \
	$(BUILD)/drivers/keyboard.o \
	$(BUILD)/drivers/mouse.o \
	$(BUILD)/drivers/e1000.o \
	$(BUILD)/drivers/fb_console.o \
	$(BUILD)/drivers/hp_stream.o \
	$(BUILD)/drivers/sdhci.o \
	$(BUILD)/drivers/xhci.o \
	$(BUILD)/drivers/intel_uhd.o \
	$(BUILD)/drivers/intel_wifi.o \
	$(BUILD)/drivers/platform_intel_dell.o \
	$(BUILD)/drivers/rtl8822be.o \
	$(BUILD)/drivers/hda.o \
	$(BUILD)/drivers/power.o \
	$(BUILD)/drivers/pci.o \
	$(BUILD)/drivers/ata.o \
	$(BUILD)/drivers/serial.o \
	$(BUILD)/arch/x86_64/gdt.o \
	$(BUILD)/arch/x86_64/idt.o \
	$(BUILD)/arch/x86_64/idt_asm.o \
	$(BUILD)/arch/x86_64/task_switch.o \
	$(BUILD)/arch/x86_64/task_switch_asm.o

ifeq ($(USE_RUST),1)
CODEC_LIBS := $(RUST_LIB)
else
KERNEL_OBJECTS += $(BUILD)/codecs_cpp.o
CODEC_LIBS :=
endif

DEPS := $(KERNEL_OBJECTS:.o=.d) $(EFI_OBJ:.o=.d) $(UEFI_HELPER_OBJ:.o=.d)

.PHONY: all clean run run-net run-install run-uefi smoke-test checksum source-checksum sign verify sign-source verify-source rust-codecs tools disk

all: $(ISO)

$(BUILD):
	mkdir -p $(BUILD) $(BUILD)/arch/x86_64 $(BUILD)/drivers $(BUILD)/efi

$(BUILD)/boot.bin: boot/boot.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/%.o: kernel/%.cpp | $(BUILD)
	mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.c | $(BUILD)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.asm | $(BUILD)
	mkdir -p $(dir $@)
	$(NASM) -f elf64 $< -o $@

$(RUST_LIB): rust/trist_codecs/src/lib.rs rust/trist_codecs/Cargo.toml
	cd rust/trist_codecs && $(CARGO) build --release -Z build-std=core --target x86_64-tristos.json

rust-codecs: $(RUST_LIB)

tools:
	$(DOTNET) build tools/TristStudio/TristStudio.csproj -c Release

disk: tools | $(BUILD)
	$(DOTNET) run --project tools/TristStudio/TristStudio.csproj -- mkdisk $(DISK_IMG) 16

$(BUILD)/efi/efi_main.o: boot/efi/efi_main.cpp kernel/uefi.hpp boot/efi/uefi_boot.hpp | $(BUILD)
	$(EFI_CXX) $(EFI_CXXFLAGS) -c $< -o $@

$(BUILD)/efi/uefi.o: kernel/uefi.cpp kernel/uefi.hpp | $(BUILD)
	$(EFI_CXX) $(EFI_CXXFLAGS) -c $< -o $@

$(EFI_BIN): $(EFI_OBJ) $(UEFI_HELPER_OBJ)
	$(EFI_CXX) $(EFI_CXXFLAGS) $^ -o $@ $(EFI_LDFLAGS)

$(EFI_IMG): $(EFI_BIN) $(BUILD)/kernel.bin | $(BUILD)
	rm -f $@
	$(MKFS_VFAT) -C $@ 1440
	$(MMD) -i $@ ::/EFI ::/EFI/BOOT ::/EFI/TRISTOS
	$(MCOPY) -i $@ $(EFI_BIN) ::/EFI/BOOT/BOOTX64.EFI
	$(MCOPY) -i $@ $(BUILD)/kernel.bin ::/EFI/TRISTOS/KERNEL.BIN

$(BUILD)/kernel.elf: $(KERNEL_OBJECTS) $(CODEC_LIBS) kernel/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJECTS) $(CODEC_LIBS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	python3 -c "from pathlib import Path; p=Path('$@'); data=p.read_bytes(); cap=$(KERNEL_MAX_BYTES); raise SystemExit(f'kernel exceeds {cap} bytes (got {len(data)})') if len(data) > cap else p.write_bytes(data + bytes(cap - len(data)))"

$(BUILD)/boot.img: $(BUILD)/boot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	cat $^ > $@

$(ISO): $(BUILD)/boot.img $(EFI_IMG)
	$(XORRISO) -as mkisofs \
		-b boot.img -no-emul-boot -boot-load-size 785 -boot-info-table \
		-eltorito-alt-boot -e efiboot.img -no-emul-boot \
		-o $@ $(BUILD)

checksum: $(ISO)
	@$(SHA256) $(ISO) > $(CHECKSUMS)
	@cat $(CHECKSUMS)

source-checksum:
	@find boot kernel apps assets lang rust tools licenses Makefile README.md SECURITY.md LICENSE THIRD_PARTY_NOTICES.md $(ALLOWED_SIGNERS) tristosbootimg.jpeg -type f -not -name '.DS_Store' -not -path '*/target/*' -not -path '*/bin/*' -not -path '*/obj/*' | LC_ALL=C sort | xargs $(SHA256) > $(SOURCE_CHECKSUMS)
	@echo "Wrote $(SOURCE_CHECKSUMS)"

sign: checksum
	$(SSH_KEYGEN) -Y sign -f $(SIGNING_KEY) -n file $(CHECKSUMS)

verify:
	$(SSH_KEYGEN) -Y verify -f $(ALLOWED_SIGNERS) -I $(SIGNER_ID) -n file -s $(ISO_SIG) < $(CHECKSUMS)

sign-source: source-checksum
	$(SSH_KEYGEN) -Y sign -f $(SIGNING_KEY) -n file $(SOURCE_CHECKSUMS)

verify-source:
	$(SSH_KEYGEN) -Y verify -f $(ALLOWED_SIGNERS) -I $(SIGNER_ID) -n file -s $(SOURCE_SIG) < $(SOURCE_CHECKSUMS)

run: $(ISO)
	$(QEMU) -cdrom $(ISO) -m 256M -serial stdio

run-net: $(ISO)
	$(QEMU) -cdrom $(ISO) -m 256M -serial stdio \
		-netdev user,id=n0 -device e1000,netdev=n0

run-install: $(ISO)
	test -f $(BUILD)/hdd.img || truncate -s 32M $(BUILD)/hdd.img
	$(QEMU) -cdrom $(ISO) -hda $(BUILD)/hdd.img -boot d -m 256M -serial stdio

run-uefi: $(ISO)
	$(QEMU) -bios /usr/share/ovmf/OVMF.fd -cdrom $(ISO) -m 256M -serial stdio

smoke-test: $(ISO)
	set -o pipefail; \
	timeout --preserve-status 10s $(QEMU) \
		-cdrom $(ISO) \
		-m 256M \
		-display none \
		-serial stdio \
		-no-reboot | tee $(BUILD)/qemu-boot.log; \
	grep -vq "Triple fault" $(BUILD)/qemu-boot.log

clean:
	rm -rf $(BUILD)

-include $(DEPS)
