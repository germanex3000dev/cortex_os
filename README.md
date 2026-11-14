# CORTEX OS

### A small x86-64 higher-half kernel, built from scratch.

**CORTEX OS** is an educational operating-system kernel written in C and
x86-64 assembly. It boots through [Limine](https://limine-bootloader.org/),
runs in the higher half of virtual memory, brings up the core x86-64
descriptor tables and interrupt hardware, prints diagnostics over a serial
port, and draws a deliberately brutalist splash screen on the framebuffer.

It is not a usable general-purpose OS yet. It is a compact, readable base for
learning how a 64-bit kernel gets from the bootloader to its first running
subsystems.

> **Status:** early development. The kernel currently boots, handles
> exceptions and hardware IRQs, and initializes a physical frame bitmap.
> There is no scheduler, filesystem, userspace, or general-purpose allocator
> yet.

------------------------------------------------------------------------

## ✦ Features

- **x86-64 higher-half kernel** linked at `0xffffffff80000000`
- **Limine boot protocol** with explicit base-revision, framebuffer, memory
  map, and HHDM requests
- **Hybrid BIOS/UEFI ISO** built by a single `make`
- **COM1 serial diagnostics** for boot logs, hex values, exceptions, and
  subsystem status
- **5-entry Global Descriptor Table** with ring 0 and ring 3 code/data
  descriptors
- **256-entry Interrupt Descriptor Table** with assembly stubs for all 32 CPU
  exceptions and 16 legacy IRQs
- **8259 PIC remapping**, with IRQ0 (PIT timer) and IRQ1 (keyboard) unmasked
- **PIT timer** configured to the classic ~18.2 Hz rate
- **Bitmap physical memory manager** that marks usable RAM free, reserves the
  kernel's own bitmap, and tracks free 4 KiB frames
- **Framebuffer renderer** with 16/24/32-bpp support, an 8x8 bitmap font,
  chunky corner brackets, a barcode motif, and CRT scanlines
- **Exception panic reporting** over serial, including vector, RIP, and error
  code
- **No external runtime dependencies** — the kernel is freestanding and links
  against no libc

------------------------------------------------------------------------

## ✦ At a glance

| Item | Details |
| --- | --- |
| Architecture | x86-64 (long mode) |
| Bootloader | Limine, protocol base revision 5 |
| Kernel location | Higher half, `0xffffffff80000000` |
| Build output | `build/cortex.iso` (BIOS + UEFI hybrid) |
| Serial console | COM1, `0x3F8`, 38400 baud, 8N1 |
| Memory model | Limine HHDM + bitmap physical frame allocator |
| Interrupts | 32 exceptions, 16 remapped PIC IRQs |
| Timer | 8254 PIT channel 0, ~18.2 Hz |
| Framebuffer | Limine framebuffer, 16/24/32 bpp |
| License | MIT |

------------------------------------------------------------------------

## ✦ Requirements

CORTEX OS is built on Linux for x86-64. The host compiler and linker are used
directly; no cross-compiler is required.

Required:

- `gcc` with x86-64 support
- `ld`
- `make`
- `xorriso`
- The Limine binaries already vendored in `limine/`

For running:

- `qemu-system-x86_64` for the BIOS boot
- OVMF firmware for the optional UEFI boot

Optional, for debugging:

- `gdb`
- `objdump`, `readelf`, and the rest of binutils

### Installing the tools

Debian / Ubuntu:

```bash
sudo apt install build-essential xorriso qemu-system-x86 ovmf gdb
```

Arch Linux:

```bash
sudo pacman -S base-devel xorriso qemu-system-x86 edk2-ovmf gdb
```

Fedora:

```bash
sudo dnf install gcc make xorriso qemu-system-x86 edk2-ovmf gdb
```

> The Limine source, BIOS stages, and EFI binaries are included in this
> repository. You do not need a system-wide Limine install just to build the
> ISO.

------------------------------------------------------------------------

## ✦ Quick start

Clone the repository and build the image:

```bash
git clone https://github.com/germanex3000dev/cortex_os.git
cd cortex_os
make
```

The build produces:

```text
build/
├── cortex.iso      # bootable hybrid BIOS/UEFI ISO
├── kernel.elf      # ELF64 kernel with symbols
└── *.o             # object files
```

Boot it in QEMU with the BIOS firmware:

```bash
make run
```

Or boot it through UEFI/OVMF:

```bash
make run-uefi
```

QEMU is configured with `-serial stdio`, so the kernel log appears directly in
your terminal.

To run without opening a graphical window:

```bash
qemu-system-x86_64 \
  -machine q35 \
  -m 256M \
  -cdrom build/cortex.iso \
  -boot d \
  -serial stdio \
  -display none \
  -no-reboot
```

Stop QEMU with `Ctrl+C`.

------------------------------------------------------------------------

## ✦ What you should see

On a successful boot, the serial console ends with something like:

```text
CORTEX OS: kernel entered via Limine
CORTEX OS: GDT loaded
CORTEX OS: IDT loaded (IRQ0 timer, IRQ1 keyboard)
HHDM offset: 0xFFFF800000000000
0x0000000000001000 len 0x000000000005F000 BOOTLOADER_RECLAIMABLE
0x0000000000060000 len 0x000000000003F000 USABLE
...
PMM top adress: 0x000000000FF6F000
PMM frames: 0x000000000000FF6F
PMM bitmap bytes: 0x0000000000001FEE
PMM bitmap phys: 0x0000000000100000
PMM bitmap virt: 0xFFFF800000100000
PMM free frames: 0x000000000000FE93
CORTEX OS: framebuffer console ready
CORTEX OS: timer IRQ active
```

The exact addresses, memory sizes, and frame counts depend on the QEMU memory
size and the Limine version. If the timer line says
`warning: no timer IRQ observed`, the interrupt path is not working.

------------------------------------------------------------------------

##  How it boots

```text
BIOS / UEFI
    │
    ▼
Limine
    │  loads the ELF, builds the memory map, sets up the HHDM
    ▼
kmain()
    │
    ├── serial_init()             COM1 diagnostics
    ├── gdt_init()                kernel/user descriptors
    ├── idt_init()                exceptions, PIC remap, IRQs
    ├── dump_memmap()              Limine memory map over serial
    ├── pmm_init()                 frame bitmap and free-frame accounting
    ├── PIT channel 0 setup
    ├── framebuffer splash
    └── wait for timer IRQ, then hlt forever
```

The kernel is linked as a higher-half ELF. Limine enters `kmain`, and all
kernel code and data use the `0xffffffff80000000` virtual base. Limine also
maps physical memory at a higher-half direct map (HHDM) offset so the kernel
can access the memory map and its own bitmap by physical address.

------------------------------------------------------------------------

##  Project structure

```text
cortex_os/
├── Makefile                 # build, ISO, and QEMU targets
├── linker.ld                # higher-half ELF layout and Limine request section
├── limine.conf              # Limine boot entry
├── README.md                # this file
├── documentation.md         # detailed technical documentation
├── LICENSE                  # MIT license
├── kernel/
│   ├── main.c               # kmain, Limine requests, framebuffer renderer
│   ├── serial.c/.h          # COM1 serial driver
│   ├── io.h                 # port I/O helpers
│   ├── gdt.c/.h             # Global Descriptor Table
│   ├── idt.c/.h             # IDT, exceptions, PIC, timer tick counter
│   ├── interrupts.S         # GDT/IDT loaders and interrupt stubs
│   ├── pmm.c/.h             # bitmap physical memory manager
│   ├── limine.h             # vendored Limine protocol header
│   └── font8x8.h            # public-domain 8x8 bitmap font
├── limine/                  # vendored Limine binaries and source
├── old/                     # original 16-bit real-mode experiments
└── build/                   # generated output (ignored by git)
```

The `old/` directory contains the first real-mode boot-sector experiments. It
is kept for history and is not part of the current build.

------------------------------------------------------------------------

##  Memory management

The physical memory manager (PMM) uses one bit per 4 KiB frame:

- `1` — the frame is in use or reserved
- `0` — the frame is free

`pmm_init()` performs the following steps:

1. Find the highest usable physical address reported by Limine.
2. Calculate the frame count and bitmap size.
3. Reserve space for the bitmap in the first usable region at or above 1 MiB.
4. Mark every frame as used.
5. Clear the bits for frames inside Limine's `USABLE` regions.
6. Re-reserve the frames occupied by the bitmap itself.
7. Reserve physical frame 0.
8. Count and report the remaining free frames.

At the moment the PMM only initializes and reports state. Allocating and
freeing frames is the next planned step. See
[documentation.md](documentation.md#9-physical-memory-manager) for the full
algorithm and bitmap layout.

------------------------------------------------------------------------

##  Documentation

For the complete technical reference — boot handoff, linker layout, GDT/IDT
details, interrupt stack frames, PIC/PIT programming, PMM internals,
framebuffer drawing, build flags, debugging, and known limitations — see
**[documentation.md](documentation.md)**.

------------------------------------------------------------------------

##  Current limitations

This is an early kernel, so several important pieces are intentionally
missing:

- No page-table management beyond what Limine sets up
- No kernel heap or `malloc`
- No public `pmm_alloc_frame()` / `pmm_free_frame()` API yet
- No user mode, syscalls, or process isolation
- No scheduler or multitasking
- No filesystem or block-device driver
- No ACPI, APIC, SMP, or multicore support
- No networking
- No keyboard input handling beyond draining the controller
- The framebuffer is a splash renderer, not a scrolling text console
- No automated test suite

------------------------------------------------------------------------

##  Roadmap

- [x] 16-bit real-mode boot experiment
- [x] Higher-half kernel booted by Limine
- [x] GDT and IDT setup
- [x] Exception and IRQ handling
- [x] Serial console
- [x] Framebuffer splash screen
- [x] Memory-map parsing and bitmap PMM initialization
- [ ] Physical frame allocation and freeing
- [ ] Kernel heap
- [ ] Virtual memory manager and page tables
- [ ] Keyboard driver and shell
- [ ] Timer and scheduler
- [ ] User mode and syscalls
- [ ] Filesystem and disk drivers
- [ ] Automated boot tests

------------------------------------------------------------------------

##  License

CORTEX OS is released under the **MIT License**. See [LICENSE](LICENSE) for the
full text.

The vendored Limine code and binaries retain their own upstream license; see
`limine/LICENSE`.

------------------------------------------------------------------------

**CORTEX OS** — small kernel, low-level details, no magic.
