CC      := gcc
LD      := ld
LIMINE  := limine/limine
XORRISO := xorriso

BUILD   := build
ISO_DIR := $(BUILD)/iso
KERNEL  := $(BUILD)/kernel.elf
ISO     := $(BUILD)/cortex.iso

CFLAGS  := -std=gnu11 -O2 -g \
           -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
           -mno-red-zone -mcmodel=kernel -mgeneral-regs-only \
           -Wall -Wextra -Ikernel

LDFLAGS := -nostdlib -static -T linker.ld -z max-page-size=0x1000

OBJS    := $(BUILD)/main.o $(BUILD)/serial.o $(BUILD)/gdt.o \
           $(BUILD)/idt.o $(BUILD)/interrupts.o $(BUILD)/pmm.o \
           $(BUILD)/keyboard.o $(BUILD)/vmm.o $(BUILD)/syscall.o \
           $(BUILD)/syscall_stubs.o $(BUILD)/user_hello.o \
           $(BUILD)/user_badread.o

.PHONY: all clean run run-uefi

all: $(ISO)

$(BUILD):
	mkdir -p $(BUILD)

$(KERNEL): $(OBJS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

$(BUILD)/%.o: kernel/%.c $(wildcard kernel/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.S | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(ISO): $(KERNEL) limine.conf | $(BUILD)
	rm -rf $(ISO_DIR)
	mkdir -p $(ISO_DIR)/boot/limine $(ISO_DIR)/EFI/BOOT
	cp $(KERNEL) $(ISO_DIR)/boot/kernel
	cp limine.conf $(ISO_DIR)/boot/limine/limine.conf
	cp limine/limine-bios.sys limine/limine-bios-cd.bin limine/limine-uefi-cd.bin $(ISO_DIR)/boot/limine/
	cp limine/BOOTX64.EFI $(ISO_DIR)/EFI/BOOT/BOOTX64.EFI
	$(XORRISO) -as mkisofs \
		-b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/limine/limine-uefi-cd.bin \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_DIR) -o $@
	$(LIMINE) bios-install $@

run: $(ISO)
	qemu-system-x86_64 -machine q35 -m 256M -cdrom $(ISO) -boot d -serial stdio

OVMF := /usr/share/OVMF/OVMF_CODE_4M.fd

run-uefi: $(ISO)
	qemu-system-x86_64 -machine q35 -m 256M -cdrom $(ISO) -boot d -serial stdio \
		-drive if=pflash,format=raw,readonly=on,file=$(OVMF)

clean:
	rm -rf $(BUILD)
