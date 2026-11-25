# CORTEX_OS

### A small x86-64 higher-half kernel, built from scratch.

**CORTEX_OS** is an educational operating-system kernel written in C and
x86-64 assembly. It boots through [Limine](https://limine-bootloader.org/),
runs in the higher half of virtual memory, brings up the core x86-64
descriptor tables and interrupt hardware, prints diagnostics over a serial
port, and draws a deliberately brutalist boot screen on the framebuffer before
switching to a full-screen text console.

It is not a usable general-purpose OS yet. It is a compact, readable base for
learning how a 64-bit kernel gets from the bootloader to its first running
subsystems.

> **Status:** early development. The kernel boots via Limine (BIOS) or our
> own custom EFI loader (UEFI), handles exceptions/IRQs, initializes a frame
> bitmap, and runs ELF programs in ring 3 from a tar initramfs. See
> `README.programs.md` for writing programs. There is still no scheduler,
> disk filesystem, or general-purpose heap.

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
- **Bitmap physical memory manager** with frame allocation, freeing, and
  free-frame accounting
- **Basic 4-level paging** with `vmm_map()` and `vmm_unmap()` for 4 KiB pages,
  on-demand page-table allocation, and TLB invalidation
- **Boot splash screen** that displays for about two seconds
- **Full-screen framebuffer text console** with automatic wrapping and
  scrolling
- **PS/2 keyboard input** with scancode decoding, shift/caps-lock handling,
  backspace line editing, and an IRQ-fed input queue
- **Interactive console commands** for `help`, `clear`, `mem`, `ticks`,
  `echo`, and `halt`
- **Framebuffer renderer** with 16/24/32-bpp support and an 8x8 bitmap font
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
| Memory model | Limine HHDM + bitmap PMM + 4-level page tables |
| Virtual memory | `vmm_map()` / `vmm_unmap()` for aligned 4 KiB pages |
| Interrupts | 32 exceptions, 16 remapped PIC IRQs |
| Timer | 8254 PIT channel 0, ~18.2 Hz |
| Keyboard | PS/2 scancode set 1 via IRQ1, 128-byte input queue |
| Boot screen | ~2 seconds, then full-screen framebuffer console |
| Framebuffer | Limine framebuffer, 16/24/32 bpp |
| License | MIT |

------------------------------------------------------------------------

## ✦ Requirements

CORTEX_OS is built on Linux for x86-64. The host compiler and linker are used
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

The first screen is a red-on-black CORTEX_OS boot graphic: a chunky wordmark,
a barcode strip, corner brackets, and CRT scanlines.

After roughly two seconds, the screen clears and becomes the system console:

```text
CORTEX_OS // SYSTEM CONSOLE
============================

BOOT COMPLETE

GDT ........... OK
IDT ........... OK
SERIAL ........ COM1 38400 8N1
KEYBOARD ...... IRQ1
TIMER ......... ACTIVE

PMM ALLOC A ... 0x0000000000060000
PMM ALLOC B ... 0x0000000000061000
PMM ALLOC C ... 0x0000000000062000
PMM REUSE D ... 0x0000000000061000
PMM FREE ...... 0x000000000000FE84

SYSTEM READY
TYPE HELP FOR COMMANDS.

> help
COMMANDS
  HELP   THIS LIST
  CLEAR  CLEAR THE SCREEN
  MEM    SHOW FREE PMM FRAMES
  TICKS  SHOW PIT TICKS
  ECHO   PRINT TEXT
  HALT   STOP THE PROCESSOR
```

Type in the console with the keyboard. `Backspace` edits the current line,
`Enter` runs the command, and the prompt returns after each command. Command
names are case-insensitive.

The serial console reports the same boot progress and ends with:

```text
CORTEX_OS: boot screen ready
CORTEX_OS: timer IRQ active
CORTEX_OS: framebuffer console ready
```

Exact addresses, memory sizes, and frame counts depend on the QEMU memory size
and the Limine version. If the timer line says
`warning: no timer IRQ observed`, the interrupt path is not working and the
boot screen falls back to a bounded busy-wait before showing the console.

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
    ├── keyboard_init()           IRQ1 scancode queue
    ├── idt_init()                exceptions, PIC remap, IRQs
    ├── dump_memmap()              Limine memory map over serial
    ├── pmm_init()                 frame bitmap
    ├── vmm_init()                 HHDM offset for page-table access
    ├── PIT channel 0 setup
    ├── framebuffer boot screen
    ├── wait ~2 seconds (36 PIT ticks)
    ├── clear screen and initialize console
    ├── print boot status and prompt
    └── loop: drain keyboard queue, then hlt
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
│   ├── main.c               # kmain, Limine requests, framebuffer, console
│   ├── serial.c/.h          # COM1 serial driver
│   ├── io.h                 # port I/O helpers
│   ├── gdt.c/.h             # Global Descriptor Table
│   ├── idt.c/.h             # IDT, exceptions, PIC, timer tick counter
│   ├── keyboard.c/.h        # PS/2 scancode decoding and input queue
│   ├── interrupts.S         # GDT/IDT loaders and interrupt stubs
│   ├── pmm.c/.h             # bitmap physical memory manager
│   ├── vmm.c/.h             # 4-level page-table walking and mapping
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
8. Count the remaining free frames.

The PMM now exposes:

```c
uint64_t pmm_alloc_frame(void);
void pmm_free_frame(uint64_t phys);
uint64_t pmm_free_count(void);
```

Allocation scans for the first free frame, marks it used, and returns its
physical address. Freeing validates alignment and bounds, rejects double
frees, then clears the bitmap bit.

See [documentation.md](documentation.md#9-physical-memory-manager) for the full
algorithm and bitmap layout.

------------------------------------------------------------------------

##  Documentation

For the complete technical reference — boot handoff, linker layout, GDT/IDT
details, interrupt stack frames, PIC/PIT programming, PMM internals,
framebuffer console, build flags, debugging, and known limitations — see
**[documentation.md](documentation.md)**.

------------------------------------------------------------------------

##  Current limitations

This is an early kernel, so several important pieces are intentionally
missing:

- Only basic 4 KiB page mapping and unmapping; empty page tables are not
  reclaimed, huge pages are not split, and there are no per-process address
  spaces
- No kernel heap or `malloc`
- Minimal user mode: one program at a time, fixed stack, no scheduler
- No scheduler or multitasking
- No disk filesystem: the initramfs is a read-only tar archive in memory
- No ACPI, APIC, SMP, or multicore support
- No networking
- Keyboard support is limited to PS/2 scancode set 1; arrow keys and other
  extended keys are ignored, so there is no cursor movement within a line
- The console command line is minimal: no history, editing buffer, or pipes
- No automated test suite

------------------------------------------------------------------------

##  Roadmap

- [x] 16-bit real-mode boot experiment
- [x] Higher-half kernel booted by Limine
- [x] GDT and IDT setup
- [x] Exception and IRQ handling
- [x] Serial console
- [x] Framebuffer boot screen
- [x] Memory-map parsing and bitmap PMM initialization
- [x] Physical frame allocation and freeing
- [x] Framebuffer text console with wrapping and scrolling
- [x] Interactive keyboard input and basic console commands
- [x] Basic 4-level page-table mapping and unmapping
- [ ] Empty page-table reclamation, protection changes, and huge-page handling
- [ ] Kernel heap
- [ ] Timer and scheduler
- [x] User mode and syscalls
- [x] tar initramfs (in-memory)
- [ ] Disk filesystem and block drivers
- [ ] Automated boot tests

------------------------------------------------------------------------

##  License

CORTEX_OS is released under the **MIT License**. See [LICENSE](LICENSE) for the
full text.

The vendored Limine code and binaries retain their own upstream license; see
`limine/LICENSE`.

------------------------------------------------------------------------

**CORTEX_OS** — small kernel, low-level details, no magic.
