BUILD := build
ISO := $(BUILD)/tristos.iso
CHECKSUMS := $(BUILD)/SHA256SUMS

NASM ?= nasm
CXX ?= g++
LD ?= ld
OBJCOPY ?= objcopy
XORRISO ?= xorriso
QEMU ?= qemu-system-x86_64
SHA256 ?= shasum -a 256

CXXFLAGS := -std=c++17 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -fno-pie -mno-red-zone -mno-sse -mno-mmx -mno-sse2 -Wall -Wextra -Werror -MMD -MP -Ikernel
LDFLAGS := -nostdlib -T kernel/linker.ld

KERNEL_OBJECTS := \
	$(BUILD)/main.o \
	$(BUILD)/crypto.o \
	$(BUILD)/cursor.o \
	$(BUILD)/fs.o \
	$(BUILD)/net.o \
	$(BUILD)/pcb.o \
	$(BUILD)/texe.o \
	$(BUILD)/vm.o \
	$(BUILD)/clock.o \
	$(BUILD)/users.o \
	$(BUILD)/settings.o \
	$(BUILD)/storage.o \
	$(BUILD)/devices.o \
	$(BUILD)/media.o \
	$(BUILD)/hardware.o \
	$(BUILD)/drivers.o \
	$(BUILD)/processes.o \
	$(BUILD)/services.o \
	$(BUILD)/arch/x86_64/task_switch.o \
	$(BUILD)/arch/x86_64/task_switch_asm.o

DEPS := $(KERNEL_OBJECTS:.o=.d)

.PHONY: all clean run smoke-test checksum

all: $(ISO)

$(BUILD):
	mkdir -p $(BUILD) $(BUILD)/arch/x86_64

$(BUILD)/boot.bin: boot/boot.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/stage2.bin: boot/stage2.asm | $(BUILD)
	$(NASM) -f bin $< -o $@

$(BUILD)/%.o: kernel/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.asm | $(BUILD)
	$(NASM) -f elf64 $< -o $@

$(BUILD)/kernel.elf: $(KERNEL_OBJECTS) kernel/linker.ld
	$(LD) $(LDFLAGS) -o $@ $(KERNEL_OBJECTS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	python3 -c "from pathlib import Path; p=Path('$@'); data=p.read_bytes(); raise SystemExit('kernel exceeds 128 sectors') if len(data) > 65536 else p.write_bytes(data + bytes(65536-len(data)))"

$(BUILD)/boot.img: $(BUILD)/boot.bin $(BUILD)/stage2.bin $(BUILD)/kernel.bin
	cat $^ > $@

$(ISO): $(BUILD)/boot.img
	$(XORRISO) -as mkisofs -b boot.img -no-emul-boot -boot-load-size 145 -boot-info-table -o $@ $(BUILD)

checksum: $(ISO)
	@$(SHA256) $(ISO) > $(CHECKSUMS)
	@cat $(CHECKSUMS)

run: $(ISO)
	$(QEMU) -cdrom $(ISO)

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
