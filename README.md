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

- `kernel/main.c` — kernel entry point, Limine requests, serial + framebuffer console
- `kernel/font8x8.h` — public-domain 8x8 bitmap font
- `linker.ld` — higher-half (0xffffffff80000000) kernel linker script
- `limine.conf` — Limine boot entry (`boot():/boot/kernel`)
