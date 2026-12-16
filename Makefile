CC          := gcc
LD          := ld
XORRISO     := xorriso
LIMINE      ?= limine/limine
LIMINE_DATA ?= limine
OVMF_DIR    ?= /usr/share/OVMF

BUILD   := build
ISO_DIR := $(BUILD)/iso
KERNEL  := $(BUILD)/kernel.elf
ISO     := $(BUILD)/cortex_os.iso
EFI_APP := $(BUILD)/BOOTX64.EFI
ESP_IMG := $(BUILD)/esp.img

CFLAGS  := -std=gnu11 -O2 -g \
           -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
           -mno-red-zone -mcmodel=kernel -mgeneral-regs-only \
           -Wall -Wextra -Ikernel

LDFLAGS := -nostdlib -static -T linker.ld -z max-page-size=0x1000

# UEFI application: Microsoft x64 ABI, PE32+ with DIR64 relocations.
EFI_CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra \
               -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
               -mno-red-zone -mcmodel=large -fno-ident \
               -fno-asynchronous-unwind-tables -Ikernel -Iefi
EFI_LDFLAGS := -nostdlib -mi386pep --subsystem 10 --image-base 0x1000000 \
               --enable-reloc-section -e efi_main

OBJS    := $(BUILD)/main.o $(BUILD)/serial.o $(BUILD)/gdt.o \
           $(BUILD)/idt.o $(BUILD)/interrupts.o $(BUILD)/pmm.o \
           $(BUILD)/keyboard.o $(BUILD)/vmm.o $(BUILD)/syscall.o \
           $(BUILD)/syscall_stubs.o $(BUILD)/user_hello.o \
           $(BUILD)/user_badread.o $(BUILD)/initrd.o $(BUILD)/elf.o \
           $(BUILD)/kmalloc.o $(BUILD)/process.o $(BUILD)/slab.o \
           $(BUILD)/memtest.o

EFI_OBJS := $(BUILD)/efi_main.o

# Userspace programs: C sources live in programs/c/, assembly in programs/asm/.
# Each becomes bin/<name> in the initrd.
PROG_CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra \
               -ffreestanding -fno-stack-protector -fno-pic -fno-pie -no-pie \
               -mno-red-zone -nostdlib -Iprograms/lib
PROG_C_SRCS   := $(wildcard programs/c/*.c)
PROG_ASM_SRCS := $(wildcard programs/asm/*.S)
PROGRAMS      := $(patsubst programs/c/%.c,$(BUILD)/programs/%,$(PROG_C_SRCS))
PROGRAMS      += $(patsubst programs/asm/%.S,$(BUILD)/programs/%,$(PROG_ASM_SRCS))
PROG_CRT0     := $(BUILD)/programs/crt0.o
PROG_ASM_LDFLAGS := -s -N $(shell $(LD) --help 2>/dev/null | grep -q no-warn-rwx-segments && echo --no-warn-rwx-segments)
INITRD_STAGE  := $(BUILD)/initrd_stage

.PHONY: all clean run run-uefi test-uefi

all: $(ISO)

$(BUILD) $(BUILD)/efi:
	mkdir -p $@

$(KERNEL): $(OBJS) linker.ld
	$(LD) $(LDFLAGS) -o $@ $(OBJS)

$(BUILD)/%.o: kernel/%.c $(wildcard kernel/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: kernel/%.S | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(EFI_APP): $(EFI_OBJS) | $(BUILD)
	$(LD) $(EFI_LDFLAGS) -o $@ $(EFI_OBJS)

$(BUILD)/efi_main.o: efi/main.c efi/uefi.h $(wildcard kernel/*.h) | $(BUILD)
	$(CC) $(EFI_CFLAGS) -c $< -o $@

$(BUILD)/programs:
	mkdir -p $@

$(PROG_CRT0): programs/crt0.S | $(BUILD)/programs
	$(CC) $(PROG_CFLAGS) -c $< -o $@

# C programs: compiled with crt0 + user linker script.
$(BUILD)/programs/%: programs/c/%.c $(PROG_CRT0) programs/linker.ld programs/lib/sys.h | $(BUILD)/programs
	$(CC) $(PROG_CFLAGS) -T programs/linker.ld -z max-page-size=0x1000 \
		-o $@ $(PROG_CRT0) $<

# Hand-written assembly programs: mini-style single RWX PT_LOAD, no crt0.
# .bss is NOBITS, so the edit buffer costs no bytes in the ELF file.
$(BUILD)/programs/%: programs/asm/%.S | $(BUILD)/programs
	$(AS) --64 -o $(BUILD)/programs/$*.o $<
	$(LD) $(PROG_ASM_LDFLAGS) -o $@ $(BUILD)/programs/$*.o
	@strip --strip-section-headers $@ 2>/dev/null || true

# Build initrd.tar from initrd/ plus the compiled programs under bin/.
$(INITRD_STAGE): $(PROGRAMS)
	rm -rf $@
	mkdir -p $@/bin
	cp -r initrd/. $@/
	@for p in $(PROGRAMS); do cp $$p $@/bin/$$(basename $$p); done

initrd.tar: $(INITRD_STAGE) $(wildcard initrd/*)
	tar --format=ustar -cf $@ -C $(INITRD_STAGE) .

# Build a FAT ESP image with the loader and files our loader reads.
$(ESP_IMG): $(EFI_APP) $(KERNEL) initrd.tar | $(BUILD)
	rm -f $@
	truncate -s 1440K $@
	mformat -i $@ ::
	mmd -i $@ ::/EFI ::/EFI/BOOT
	mcopy -i $@ $(EFI_APP) ::/EFI/BOOT/BOOTX64.EFI
	mcopy -i $@ $(KERNEL) ::/kernel.elf
	mcopy -i $@ initrd.tar ::/initrd.tar

$(ISO): $(KERNEL) limine.conf initrd.tar $(ESP_IMG) | $(BUILD)
	rm -rf $(ISO_DIR)
	mkdir -p $(ISO_DIR)/boot/limine $(ISO_DIR)/EFI/BOOT
	cp $(KERNEL) $(ISO_DIR)/boot/kernel
	cp limine.conf $(ISO_DIR)/boot/limine/limine.conf
	cp $(LIMINE_DATA)/limine-bios.sys $(LIMINE_DATA)/limine-bios-cd.bin $(ISO_DIR)/boot/limine/
	# Our custom loader is the UEFIboot image; Limine remains BIOS-only.
	cp $(ESP_IMG) $(ISO_DIR)/boot/esp.img
	cp $(EFI_APP) $(ISO_DIR)/EFI/BOOT/BOOTX64.EFI
	cp $(KERNEL) $(ISO_DIR)/kernel.elf
	cp initrd.tar $(ISO_DIR)/boot/initrd.tar
	cp initrd.tar $(ISO_DIR)/initrd.tar
	$(XORRISO) -as mkisofs \
		-b boot/limine/limine-bios-cd.bin \
		-no-emul-boot -boot-load-size 4 -boot-info-table \
		--efi-boot boot/esp.img \
		-efi-boot-part --efi-boot-image --protective-msdos-label \
		$(ISO_DIR) -o $@
	$(LIMINE) bios-install $@

run: $(ISO)
	qemu-system-x86_64 -machine q35 -m 256M -cdrom $(ISO) -boot d -serial stdio


run-uefi: $(ISO)
	cp $(OVMF_DIR)/OVMF_VARS_4M.fd $(BUILD)/OVMF_VARS.fd
	chmod u+w $(BUILD)/OVMF_VARS.fd
	qemu-system-x86_64 -machine q35 -m 256M -cdrom $(ISO) -boot d -serial stdio \
		-drive if=pflash,format=raw,readonly=on,file=$(OVMF_DIR)/OVMF_CODE_4M.fd \
		-drive if=pflash,format=raw,file=$(BUILD)/OVMF_VARS.fd

# Headless UEFI smoke test via serial.
test-uefi: $(ISO)
	cp $(OVMF_DIR)/OVMF_VARS_4M.fd $(BUILD)/OVMF_VARS.fd
	chmod u+w $(BUILD)/OVMF_VARS.fd
	timeout 30 qemu-system-x86_64 -machine q35 -m 256M -cdrom $(ISO) -boot d \
		-display none -serial stdio \
		-drive if=pflash,format=raw,readonly=on,file=$(OVMF_DIR)/OVMF_CODE_4M.fd \
		-drive if=pflash,format=raw,file=$(BUILD)/OVMF_VARS.fd

clean:
	rm -rf $(BUILD)
