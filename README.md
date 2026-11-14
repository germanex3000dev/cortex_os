# Cortex OS

A minimal x86-64 higher-half kernel booted by [Limine](https://limine-bootloader.org/).

## Build

Requires `gcc`, `ld`, `xorriso`, `make`, and the Limine binaries in `limine/`.

```bash
make
```

This produces a hybrid BIOS/UEFI ISO at `build/cortex.iso`.

## Run

```bash
make run        # BIOS (SeaBIOS)
make run-uefi   # UEFI (OVMF)
```

## Layout

- `kernel/main.c` — kernel entry point, Limine requests, framebuffer console
- `kernel/gdt.c` / `kernel/gdt.h` — 5-entry GDT (null, ring-0 code/data, ring-3 code/data)
- `kernel/idt.c` / `kernel/idt.h` — 256-entry IDT, exception handlers, remapped 8259 PIC
- `kernel/interrupts.S` — GDT/IDT loaders and exception/IRQ assembly stubs
- `kernel/serial.c` / `kernel/serial.h` — COM1 serial output
- `kernel/io.h` — port I/O helpers
- `kernel/font8x8.h` — public-domain 8x8 bitmap font
- `linker.ld` — higher-half (0xffffffff80000000) kernel linker script
- `limine.conf` — Limine boot entry (`boot():/boot/kernel`)
