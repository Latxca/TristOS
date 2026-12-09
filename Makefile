BUILD := build
ISO := $(BUILD)/tristos.iso
CHECKSUMS := $(BUILD)/SHA256SUMS
EFI_IMG := $(BUILD)/efiboot.img
EFI_BIN := $(BUILD)/BOOTX64.EFI
EFI_OBJ := $(BUILD)/efi/efi_main.o
UEFI_HELPER_OBJ := $(BUILD)/efi/uefi.o

NASM ?= nasm
CXX ?= g++
EFI_CXX ?= x86_64-w64-mingw32-g++
LD ?= ld
OBJCOPY ?= objcopy
XORRISO ?= xorriso
QEMU ?= qemu-system-x86_64
SHA256 ?= shasum -a 256
MKFS_VFAT ?= mkfs.vfat
MMD ?= mmd
MCOPY ?= mcopy

CXXFLAGS := -std=c++17 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel -Iboot/efi
EFI_CXXFLAGS := -std=c++17 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel -Iboot/efi
EFI_LDFLAGS := -nostdlib -Wl,--subsystem,10 -e efi_main
LDFLAGS := -nostdlib -T kernel/linker.ld

KERNEL_MAX_BYTES := 131072

KERNEL_OBJECTS := \
	$(BUILD)/main.o \
	$(BUILD)/crypto.o \
	$(BUILD)/cursor.o \
	$(BUILD)/fs.o \
	$(BUILD)/invoker.o \
	$(BUILD)/shell.o \
	$(BUILD)/version.o \
	$(BUILD)/net.o \
	$(BUILD)/pcb.o \
	$(BUILD)/texe.o \
	$(BUILD)/vm.o \
	$(BUILD)/clock.o \
	$(BUILD)/users.o \
	$(BUILD)/settings.o \
	$(BUILD)/storage.o \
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
	$(BUILD)/telephony.o \
	$(BUILD)/api.o \
	$(BUILD)/fs_io.o \
	$(BUILD)/uefi.o \
	$(BUILD)/panic.o \
	$(BUILD)/drivers/keyboard.o \
	$(BUILD)/drivers/e1000.o \
	$(BUILD)/arch/x86_64/task_switch.o \
	$(BUILD)/arch/x86_64/task_switch_asm.o

DEPS := $(KERNEL_OBJECTS:.o=.d) $(EFI_OBJ:.o=.d) $(UEFI_HELPER_OBJ:.o=.d)

.PHONY: all clean run run-uefi smoke-test checksum

all: $(ISO)

$(BUILD):
	mkdir -p $(BUILD) $(BUILD)/arch/x86_64 $(BUILD)/efi

$(BUILD)/boot.bin: boot/boot.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/%.o: kernel/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.asm | $(BUILD)
	$(NASM) -f elf64 $< -o $@

$(BUILD)/efi/efi_main.o: boot/efi/efi_main.cpp kernel/uefi.hpp boot/efi/uefi_boot.hpp | $(BUILD)
	$(EFI_CXX) $(EFI_CXXFLAGS) -c $< -o $@

$(BUILD)/efi/uefi.o: kernel/uefi.cpp kernel/uefi.hpp | $(BUILD)
	$(EFI_CXX) $(EFI_CXXFLAGS) -c $< -o $@

$(EFI_BIN): $(EFI_OBJ) $(UEFI_HELPER_OBJ)
	$(EFI_CXX) $(EFI_CXXFLAGS) $^ -o $@ $(EFI_LDFLAGS)

$(EFI_IMG): $(EFI_BIN) | $(BUILD)
	rm -f $@
	$(MKFS_VFAT) -C $@ 1440
	$(MMD) -i $@ ::/EFI ::/EFI/BOOT
	$(MCOPY) -i $@ $< ::/EFI/BOOT/BOOTX64.EFI

$(BUILD)/kernel.elf: $(KERNEL_OBJECTS) kernel/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJECTS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	python3 -c "from pathlib import Path; p=Path('$@'); data=p.read_bytes(); cap=$(KERNEL_MAX_BYTES); raise SystemExit(f'kernel exceeds {cap} bytes') if len(data) > cap else p.write_bytes(data + bytes(cap - len(data)))"

$(BUILD)/boot.img: $(BUILD)/boot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	cat $^ > $@

$(ISO): $(BUILD)/boot.img $(EFI_IMG)
	$(XORRISO) -as mkisofs \
		-b boot.img -no-emul-boot -boot-load-size 273 -boot-info-table \
		-eltorito-alt-boot -e efiboot.img -no-emul-boot \
		-o $@ $(BUILD)

checksum: $(ISO)
	@$(SHA256) $(ISO) > $(CHECKSUMS)
	@cat $(CHECKSUMS)

run: $(ISO)
	$(QEMU) -cdrom $(ISO)

run-uefi: $(ISO)
	$(QEMU) -bios /usr/share/ovmf/OVMF.fd -cdrom $(ISO)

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
