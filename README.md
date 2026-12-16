# CORTEX_OS

### A small x86-64 higher-half kernel, built from scratch.

>This shit is sooooo much pain. I feel like I'm frying my braincells

Don't use this shit. You can't even install it yet, it has no real "programs", 
and no real functioning shell

I have some tihngs to say. The lates updates (The latest commit) about big memory related
stuff were done with AI assistance. I let AI explain how certain concepts worked, and on some 
parts, even how to implement them in C. I'm very sleep deprived, and this project is getting out of hand,
I truly need a break.

I will probably check up and improve the code in the next couple days

Anyways, have a nice day

---
EMDASHEMDASHEMDASHEMDASH

**CORTEX_OS** is an educational operating-system kernel written in C and
x86-64 assembly. On BIOS it boots through [Limine](https://limine-bootloader.org/);
on UEFI it boots through our own EFI application in `efi/`. Both paths use the
Limine boot protocol to hand off to the kernel. The kernel runs in the higher
half of virtual memory, brings up the core x86-64 descriptor tables and
interrupt hardware, prints diagnostics over a serial port, draws a deliberately
brutalist boot screen on the framebuffer, and switches to a full-screen text
console with a few commands - including running ELF programs from a tar
initramfs.

It is not a usable general-purpose OS yet. It is a compact, readable base for
learning how a 64-bit kernel gets from the bootloader to its first running
subsystems.

> **Status:** early development. The kernel boots via Limine (BIOS) or our
> custom EFI loader (UEFI), handles exceptions/IRQs, initializes a frame
> bitmap, and runs ELF programs in ring 3 from a tar initramfs. See
> `README.programs.md` for writing programs. There is still no scheduler,
> cellFS (the planned simple filesystem), or general-purpose heap.

------------------------------------------------------------------------

##  Features

- **x86-64 higher-half kernel** linked at `0xffffffff80000000`
- **Two boot paths**: Limine for BIOS, a custom UEFI application for EFI,
  both using the Limine protocol (base revision 5)
- **Limine requests** for base revision, framebuffer, memory map, HHDM,
  modules, and executable address
- **COM1 serial diagnostics** for boot logs, hex values, exceptions, and
  subsystem status
- **7-entry Global Descriptor Table** with ring 0 and ring 3 code/data
  descriptors and a 64-bit TSS (two entries)
- **256-entry Interrupt Descriptor Table** with assembly stubs for all 32 CPU
  exceptions and 16 legacy IRQs
- **8259 PIC remapping**, with IRQ0 (PIT timer) and IRQ1 (keyboard) unmasked
- **PIT timer** configured to the classic ~18.2 Hz rate
- **Bitmap physical memory manager** with frame allocation, freeing, and
  free-frame accounting
- **Kernel heap and slab allocator**: `kmalloc`/`kzalloc`/`kfree`/`krealloc`
  backed by PMM frames with a first-fit free list, plus fixed-size slab caches
  for small kernel objects
- **4-level paging and user virtual memory**: 4 KiB mappings, 2 MiB / 1 GiB
  huge-page mappings with automatic splitting, empty page-table reclamation,
  accessed/dirty-bit control, per-process address spaces, and copy-on-write
  page support
- **Demand paging and per-process VMAs**: anonymous `mmap`/`munmap`, `brk`
  heap growth/shrink, growable user stack with a guard page, per-process page
  accounting and limits, and page-fault resolution for user access
- **SYSCALL/SYSRET user mode**: ring 3 programs, 14 syscalls
  (`exit`, `putchar`, `write`, `open`, `read`, `close`, `list`, `stat`,
  `mprotect`, `getchar`, `save`, `sysinfo`, `brk`, `mmap`, `munmap`), a kernel
  syscall stack, and fault isolation (a faulting program is killed instead of
  halting the kernel)
- **A 288-byte editor**: `programs/asm/edit.S` is a freestanding assembly program
  that opens an initrd file, echoes typed text, handles Backspace, and saves
  with ESC - no libc and no crt0
- **A raw-text `asmfetch` port**: `programs/asm/asmfetch.S` prints OS, uptime,
  memory and CPU from a single `sysinfo` syscall, without a logo or libc
- **User programs with arguments**: `argc`/`argv` are placed on the initial
  user stack; `programs/c/cat.c` and `programs/c/ls.c` use the file syscalls
- **ELF64 program loader** that maps `PT_LOAD` segments of user programs
  into a user address space
- **tar initramfs**: a read-only ustar archive passed as a Limine module and
  parsed in memory, with shell commands to list, print, and run files
- **Boot splash screen** that displays for about two seconds
- **Full-screen framebuffer text console** with automatic wrapping and
  scrolling
- **PS/2 keyboard input** with scancode decoding, shift/caps-lock handling,
  backspace line editing, and an IRQ-fed input queue
- **Interactive console commands** for `help`, `clear`, `mem`, `memtest`,
  `ticks`, `echo`, `halt`, `ls`, `cat`, and `run`
- **Framebuffer renderer** with 16/24/32-bpp support and an 8x8 bitmap font
- **Exception panic reporting** over serial, including vector, RIP, and error
  code
- **No external runtime dependencies** - the kernel is freestanding and links
  against no libc

------------------------------------------------------------------------

##  At a glance

| Item | Details |
| --- | --- |
| Architecture | x86-64 (long mode) |
| Bootloader | Limine (BIOS) or built-in `efi/` bootloader (UEFI), Limine protocol base revision 5 |
| Kernel location | Higher half, `0xffffffff80000000` |
| Build output | `build/cortex.iso` (BIOS + UEFI hybrid) |
| Serial console | COM1, `0x3F8`, 38400 baud, 8N1 |
| Memory model | Bootloader-provided HHDM + refcounted bitmap PMM + kernel heap + slab caches |
| Virtual memory | 4 KiB + huge-page mappings with splitting, demand paging, VMAs, COW support |
| User ABI | SYSCALL/SYSRET, 14 syscalls, argc/argv, `brk`/`mmap`/`munmap`, initrd file descriptors |
| Interrupts | 32 exceptions, 16 remapped PIC IRQs |
| Timer | 8254 PIT channel 0, ~18.2 Hz |
| Keyboard | PS/2 scancode set 1 via IRQ1, 128-byte input queue |
| Boot screen | ~2 seconds, then full-screen framebuffer console |
| Framebuffer | Bootloader framebuffer, 16/24/32 bpp |
| Initramfs | ustar archive (`initrd.tar`) with ELF programs under `bin/` |
| License | MIT |

------------------------------------------------------------------------

##  Requirements

CORTEX_OS is built on Linux for x86-64. The host compiler and linker are used
directly; no cross-compiler is required.

Required:

- `gcc` with x86-64 support
- `ld`
- `make`
- `xorriso`
- `mtools` (`mformat`, `mmd`, `mcopy` - used to build the FAT EFI system partition)
- `tar` and `truncate` (coreutils)
- The Limine binaries already vendored in `limine/`

For running:

- `qemu-system-x86_64` for the BIOS boot
- OVMF firmware for the UEFI boot

Optional, for debugging:

- `gdb`
- `objdump`, `readelf`, and the rest of binutils

### Installing the tools

Debian / Ubuntu:

```bash
sudo apt install build-essential xorriso mtools qemu-system-x86 ovmf gdb
```

Arch Linux:

```bash
sudo pacman -S base-devel xorriso mtools qemu-system-x86 edk2-ovmf gdb
```

Fedora:

```bash
sudo dnf install gcc make xorriso mtools qemu-system-x86 edk2-ovmf gdb
```

> The Limine source, BIOS stages, and EFI binaries are included in this
> repository. You do not need a system-wide Limine install just to build the
> ISO.

------------------------------------------------------------------------

##  Quick start

Clone the repository and build the image:

```bash
git clone https://github.com/germanex3000dev/cortex_os.git
cd cortex_os
make
```

The build produces:

```text
build/
|-- cortex.iso          # bootable hybrid BIOS/UEFI ISO
|-- kernel.elf          # ELF64 kernel with symbols
|-- BOOTX64.EFI         # custom UEFI bootloader (PE32+)
|-- esp.img             # FAT image with the bootloader, kernel and initrd
|-- programs/           # compiled user programs (ELF64)
|-- initrd_stage/       # staging tree for the initramfs
`-- *.o                 # object files

initrd.tar              # generated at the repository root, packed into the ISO
```

Boot it in QEMU with the BIOS firmware (Limine):

```bash
make run
```

Or boot it through UEFI/OVMF (custom EFI loader):

```bash
make run-uefi
```

QEMU is configured with `-serial stdio`, so the kernel log appears directly in
your terminal. For a headless UEFI smoke test, `make test-uefi` runs OVMF with
`-display none` and stops after a timeout.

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

##  What you should see

The first screen is a red-on-black CORTEX_OS boot graphic: a chunky wordmark,
a barcode strip, corner brackets, and CRT scanlines.

After roughly two seconds, the screen clears and becomes the system console.
A small ELF program from the initrd also runs automatically at boot as a
selftest, so its output appears on the serial console.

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
  HELP        THIS LIST
  CLEAR       CLEAR THE SCREEN
  MEM         SHOW FREE PMM FRAMES
  TICKS       SHOW PIT TICKS
  ECHO        PRINT TEXT
  HALT        STOP THE PROCESSOR
  LS          LIST INITRD FILES
  CAT <PATH>  PRINT AN INITRD FILE
  RUN <PATH>  RUN AN ELF PROGRAM FROM THE INITRD

EXAMPLES
  LS
  CAT /hello.txt
  RUN /bin/hello
  RUN /bin/cat /hello.txt
  RUN /bin/edit
  RUN /bin/asmfetch
```

Type in the console with the keyboard. `Backspace` edits the current line,
`Enter` runs the command, and the prompt returns after each command. Command
names are case-insensitive, but paths passed to `cat` and `run` are not.

`run /bin/edit` starts the tiny editor on `/notes.txt` (or on a path you pass
as the first argument). It shows the file, echoes what you type, and saves
into the in-memory initrd when you press **ESC**. The buffer holds 512 bytes
and no changes survive a reboot.

The serial console reports boot progress and the user-program selftest,
ending with something like:

```text
CORTEX_OS: boot screen ready
CORTEX_OS: timer IRQ active
CORTEX_OS: framebuffer console ready
CORTEX_OS: running user selftest via initrd ELF loader
PROG: entering ring 3 at RIP 0x0000000000400000
Hello from a cortex_os userspace program!
This ELF was loaded from the initrd by the kernel.
1 + 2 = 3
USER: exit syscall (code 0x0000000000000000)
PROG: PMM frames free before/after: 0x.../0x...
PROG: exited with code 0x0000000000000000
```

Exact addresses, memory sizes, frame counts, and entry RIPs depend on the QEMU
memory size and the bootloader. If the timer line says
`warning: no timer IRQ observed`, the interrupt path is not working and the
boot screen falls back to a bounded busy-wait before showing the console.

------------------------------------------------------------------------

##  How it boots

```text
BIOS                    UEFI
  |                       |
  v                       v
Limine            efi/BOOTX64.EFI
  |                       |  reads \kernel.elf + \initrd.tar from the ESP,
  |                       |  loads the ELF, builds page tables, fills the
  |                       |  Limine responses, ExitBootServices
  `----------+------------+
             v
           kmain()
             |
             |-- serial_init()             COM1 diagnostics
             |-- gdt_init()                kernel/user descriptors, TSS
             |-- keyboard_init()           IRQ1 scancode queue
             |-- idt_init()                exceptions, PIC remap, IRQs
             |-- dump_memmap()             memory map over serial
             |-- pmm_init()                frame bitmap
             |-- initrd_init()             parse initrd.tar from the module
             |-- framebuffer copy          console survives the CR3 switch
             |-- vmm_kernel_init()         kernel page tables + CR3 switch
             |-- syscall_init()            SYSCALL MSRs
             |-- PIT channel 0 setup
             |-- framebuffer boot screen
             |-- wait ~2 seconds (36 PIT ticks)
             |-- clear screen, initialize console, print status
             |-- run /bin/hello from the initrd (user-mode selftest)
             `-- loop: drain keyboard/serial input, then hlt
```

The kernel is linked as a higher-half ELF at `0xffffffff80000000`. Whichever
bootloader is used, it loads the kernel's segments, reports the memory map,
framebuffer, HHDM offset, executable address, and the initrd module through
Limine protocol responses, and enters `kmain`. The kernel then builds its own
page tables and switches CR3, keeping the HHDM so the initrd, framebuffer, and
response structures stay reachable.

------------------------------------------------------------------------

##  Project structure

```text
cortex_os/
|-- Makefile                 # build, ISO, programs, and QEMU targets
|-- linker.ld                # higher-half ELF layout and Limine request section
|-- limine.conf              # Limine boot entry (BIOS)
|-- initrd.tar               # generated ustar archive (kernel + programs)
|-- initrd/                  # files packed into the initrd
|   `-- hello.txt, second.txt
|-- README.md                # this file
|-- README.programs.md       # guide to writing user programs
|-- documentation.md         # detailed technical documentation
|-- LICENSE                  # MIT license
|-- kernel/
|   |-- main.c               # kmain, Limine requests, console, shell, run_program
|   |-- serial.c/.h          # COM1 serial driver
|   |-- io.h                 # port I/O helpers
|   |-- gdt.c/.h             # Global Descriptor Table and TSS
|   |-- idt.c/.h             # IDT, exceptions, PIC, timer tick counter
|   |-- interrupts.S         # GDT/IDT loaders and interrupt stubs
|   |-- keyboard.c/.h        # PS/2 scancode decoding and input queue
|   |-- pmm.c/.h             # bitmap physical memory manager
|   |-- vmm.c/.h             # page tables, huge pages, COW, address spaces
|   |-- syscall.c/.h         # syscall dispatcher and MSR setup
|   |-- kmalloc.c/.h         # tiny kernel heap (bump + free list)
|   |-- slab.c/.h            # fixed-size kernel object caches
|   |-- memtest.c/.h         # kernel memory self-tests (MEMTEST command)
|   |-- process.c/.h         # current process, VMAs, fd table, accounting
|   |-- syscall_stubs.S      # SYSCALL entry, ring-3 transition, fault return
|   |-- elf.c/.h             # ELF64 program loader
|   |-- initrd.c/.h          # ustar initramfs parser
|   |-- console.h            # kputchar declaration
|   |-- user_hello.S         # legacy raw-blob ring-3 test program
|   |-- user_badread.S       # legacy raw-blob fault test program
|   |-- limine.h             # vendored Limine protocol header
|   `-- font8x8.h            # public-domain 8x8 bitmap font
|-- efi/
|   |-- main.c               # custom UEFI bootloader
|   `-- uefi.h               # minimal UEFI types and protocols
|-- programs/
|   |-- crt0.S               # user program entry point
|   |-- linker.ld            # user program ELF layout (0x400000)
|   |-- c/                   # C user programs (hello, ls, cat, mem, ...)
|   |-- asm/                 # assembly user programs (edit, asmfetch)
|   `-- lib/sys.h            # syscall wrappers
|-- limine/                  # vendored Limine binaries and source
|-- old/                     # original 16-bit real-mode experiments
`-- build/                   # generated output (ignored by git)
```

The `old/` directory contains the first real-mode boot-sector experiments. It
is kept for history and is not part of the current build. The raw-blob test
programs in `kernel/user_*.S` are likewise kept for reference; normal programs
are built from `programs/`.

------------------------------------------------------------------------

##  Memory management

The physical memory manager (PMM) uses one bit per 4 KiB frame:

- `1` - the frame is in use or reserved
- `0` - the frame is free

`pmm_init()` performs the following steps:

1. Find the highest usable physical address reported by the bootloader.
2. Calculate the frame count and bitmap size.
3. Reserve space for the bitmap in the first usable region at or above 1 MiB.
4. Mark every frame as used.
5. Clear the bits for frames inside the bootloader's `USABLE` regions.
6. Re-reserve the frames occupied by the bitmap itself.
7. Reserve physical frame 0 and a contiguous run of frames for the refcount
   table.
8. Count the remaining free frames.

The PMM exposes:

```c
uint64_t pmm_alloc_frame(void);
uint64_t pmm_alloc_contiguous(uint64_t count);
uint64_t pmm_alloc_contiguous_aligned(uint64_t count, uint64_t alignment);
void pmm_free_frame(uint64_t phys);
bool pmm_ref_frame(uint64_t phys);
uint64_t pmm_free_count(void);
```

Allocation scans for the first free frame, marks it used, and returns its
physical address. Each frame has a reference count: `pmm_free_frame()` drops
one reference and returns the frame to the bitmap only at zero, and
`pmm_ref_frame()` adds a reference for shared mappings. Freeing validates
alignment and bounds and rejects double frees. Contiguous allocation supports
aligned chunks for huge pages. The ELF loader and user-program runner
allocate frames from here and return them when a program exits or faults.

The kernel heap (`kmalloc`/`krealloc`) coalesces free blocks and returns whole
empty pages to the PMM. `sysinfo` exposes `heap_used` and `heap_free` bytes,
and the `mem` shell command prints PMM, heap, and slab statistics. Small
fixed-size kernel objects use `kernel/slab.c` caches (16 to 2048 bytes) that
take whole frames and return empty slab pages.

The VMM supports 4 KiB mappings plus 2 MiB and 1 GiB huge-page mappings that
split on demand. Unmapping a user page reclaims any now-empty page-table pages,
and the accessed/dirty bits can be cleared and inspected. User address spaces
use VMAs and demand paging: `brk`/`mmap` reserve regions, pages are allocated
on first touch, and a growable stack VMA extends down from the initial 16 stack
pages to 64 pages behind a guard page. Each process tracks mapped pages against
a 16384-page (64 MiB) limit. Copy-on-write primitives (`PTE_COW`,
`pmm_ref_frame()`, `vmm_break_cow()`) are in place for future `fork()`.

See [documentation.md](documentation.md#9-physical-memory-manager) for the full
algorithm and internals.

------------------------------------------------------------------------

##  Documentation

- **[README.programs.md](README.programs.md)** - writing and adding user
  programs, plus the syscall ABI.
- **[documentation.md](documentation.md)** - complete technical reference:
  boot handoff, linker layout, GDT/IDT details, interrupt stack frames,
  PIC/PIT programming, PMM internals, framebuffer console, build flags,
  debugging, and known limitations. (Some of the older sections predate the
  EFI loader and userspace work.)

------------------------------------------------------------------------

##  Current limitations

This is an early kernel, so several important pieces are intentionally
missing:

- One program runs at a time: there is no scheduler, `fork()`, or multiple
  concurrent processes, so copy-on-write is a tested kernel primitive but is
  not yet user-visible
- Memory is not backed by swap or disk; the heap/slab allocators and PMM are
  not thread-safe (single CPU, no locks needed yet)
- The slab allocator covers objects up to 2048 bytes; larger allocations use
  `kmalloc`
- Minimal user mode: no environment block, signals, or dynamic linking
- No cellFS yet: the initramfs is a read-only tar archive in memory
- No ACPI, APIC, SMP, or multicore support
- No networking
- Keyboard support is limited to PS/2 scancode set 1; arrow keys and other
  extended keys are ignored, so there is no cursor movement within a line
- The console command line is minimal: no history, editing buffer, or pipes
- `MEMTEST` runs in-kernel memory self-tests, but there is no automated CI
  suite

------------------------------------------------------------------------

##  Roadmap

**Done**

- [x] 16-bit real-mode boot experiment
- [x] Higher-half kernel booted by Limine (BIOS) and a custom loader (UEFI)
- [x] GDT and IDT setup, including ring-3 descriptors and TSS
- [x] Exception and IRQ handling (PIC, PIT, keyboard), with ring-3 fault isolation
- [x] Serial console with output and polling receive (headless commands)
- [x] Framebuffer boot screen and full-screen text console
- [x] Memory-map parsing and bitmap PMM with allocation/free/accounting
- [x] Basic 4-level page tables and per-process address spaces
- [x] Tiny kernel heap (`kmalloc`/`kzalloc`/`kfree`)
- [x] Interactive keyboard input and shell commands
- [x] tar initramfs parsed in memory
- [x] ELF64 program loader with `.bss` and NX handling
- [x] SYSCALL/SYSRET user mode, argc/argv, and 14 syscalls
- [x] User programs (`hello`, `ls`, `cat`, `edit`, `asmfetch`) with initrd file descriptors
- [x] Custom UEFI bootloader with Limine-protocol handoff
- [x] `sysinfo` syscall exposing PIT ticks and PMM frame counts to userspace
- [x] In-place initrd writes via `save` (RAM-backed, up to one 512-byte tar block)

**Memory and virtual memory**

- [x] Empty page-table reclamation on unmap
- [x] Protection changes (`mprotect` syscall and `vmm_protect()`)
- [x] Dirty/accessed-bit handling
- [x] 2 MiB / 1 GiB huge pages with splitting
- [x] Guard pages and user stack growth
- [x] PMM statistics/assertions and bounds checks in the bitmap helpers
- [x] Heap coalescing and returning whole free pages to the PMM
- [x] Memory statistics exposed via `sysinfo` (total/free 4 KiB frames)
- [x] `realloc` for the kernel heap (`krealloc`)
- [x] Kernel heap statistics exposed via `sysinfo` (used/free bytes)
- [x] A real virtual-memory allocator (`mmap`/`brk`) for user programs
- [x] Per-process memory accounting and limits
- [x] Demand paging with a page-fault handler
- [x] Copy-on-write pages (kernel primitive ready; user COW awaits fork)
- [x] Slab allocator / fixed-size caches for kernel objects

**Programs and execution**

- [ ] Preemptive scheduler with a timer-driven context switch
- [ ] Multiple concurrent processes, PIDs, and a proper process control block
- [ ] Kernel threads and synchronization primitives (spinlocks, semaphores)
- [ ] Environment block (envp) and a richer startup ABI
- [ ] Relocations / PIE and shared libraries
- [ ] Signals and userspace fault handling
- [ ] `fork`/`exec` style process lifecycle and wait/exit statuses to the shell

**Files and storage - cellFS (CELL)**

cellFS is my own from-scratch filesystem for CORTEX_OS, designed around KISS.
Confirmed design: a **4096-byte allocation unit called a cell**, managed by an
allocation bitmap (the same idea as the PMM bitmap); **hierarchical** names in
v1 with folders; **16-byte maximum name length**; a folder fits in a single
cell; each file table entry records the file's **length in cells and exact
size in bytes**. Everything else - on-disk layout, the rest of the file table,
timestamps, permissions, journaling - is still unspecified. Planning only;
development is currently paused. Exploratory idea: simple text "core documents"
in the spirit of TempleOS HolyC text documents, DocDol (embedding code, images, sound).

- [ ] Implement cellFS (bitmap of 4096-byte cells, hierarchical v1 folders)
- [ ] File table entries (length in cells + exact byte size) and file creation
- [ ] Writable files and `creat` / `seek` syscalls
- [ ] Single-cell folders with 16-byte names
- [ ] Optional later: back cellFS with a simple disk driver (no generic VFS)
- [ ] Exploratory: HolyC-style "core document" format

**Devices and platform**

- [ ] ACPI table parsing (RSDP/RSDT/MADT)
- [ ] APIC/IOAPIC support and timer via HPET/TSC deadline
- [ ] SMP and multicore boot
- [ ] USB (xHCI) keyboard and storage
- [ ] Graphics improvements: better console fonts, 24-bpp modes, double buffering
- [ ] RTC / wall-clock time and a `@time` syscall

**Shell and user experience**

- [ ] Arrow-key line editing and command history
- [ ] Shell pipelines, redirection, and background jobs (once processes exist)
- [ ] More user programs (shell builtins moved to userspace, `echo`, `meminfo`)
- [ ] Panic/assertion helpers with stack traces (`addr2line`-friendly)

**Testing and quality**

- [ ] Automated boot tests for both BIOS and UEFI paths
- [ ] Unit tests for the PMM, heap, tar parser, and ELF loader
- [ ] CI integration (build + QEMU smoke tests)
- [ ] Real-hardware testing on a few machines
- [ ] Fuzz the syscall/user-pointer validation paths

------------------------------------------------------------------------

##  License

CORTEX_OS is released under the **MIT License**. See [LICENSE](LICENSE) for the
full text.

The vendored Limine code and binaries retain their own upstream license; see
`limine/LICENSE`.

------------------------------------------------------------------------

**CORTEX_OS** - small kernel, low-level details, no magic.
