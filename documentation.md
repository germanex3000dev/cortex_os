# CORTEX_OS - Technical Documentation

This document describes the design and implementation of CORTEX_OS as it
currently exists. It is intended for someone reading the source for the first
time, modifying the kernel, or using it as a starting point for their own
x86-64 kernel.

CORTEX_OS is a small, freestanding x86-64 kernel. On BIOS it boots through
Limine; on UEFI it boots through its own EFI application in `efi/`. Both paths
use the Limine boot protocol to hand off to the kernel. The kernel runs in the
higher half of virtual memory, installs its own descriptor tables, handles CPU
exceptions and legacy PIC interrupts, reports diagnostics over a serial port,
initializes a bitmap physical memory manager and a small kernel heap, parses a
tar initramfs, draws a boot screen on the framebuffer, and switches to a
full-screen text console that can run ELF user programs from the initramfs.

The project is deliberately small. Most files are a few hundred lines, and
there are no hidden frameworks or runtime libraries.

---

## Table of contents

1. [Overview](#1-overview)
2. [Requirements and build environment](#2-requirements-and-build-environment)
3. [Repository layout](#3-repository-layout)
4. [Build system](#4-build-system)
5. [Boot process](#5-boot-process)
6. [Serial console](#6-serial-console)
7. [Global Descriptor Table](#7-global-descriptor-table)
8. [Interrupts and exceptions](#8-interrupts-and-exceptions)
9. [Physical memory manager](#9-physical-memory-manager)
10. [Kernel heap](#10-kernel-heap)
11. [Virtual memory manager](#11-virtual-memory-manager)
12. [Initramfs (tar archive)](#12-initramfs-tar-archive)
13. [ELF64 program loader](#13-elf64-program-loader)
14. [User mode and syscalls](#14-user-mode-and-syscalls)
15. [Framebuffer, boot screen, and console](#15-framebuffer-boot-screen-and-console)
16. [Runtime call flow](#16-runtime-call-flow)
17. [Debugging](#17-debugging)
18. [Troubleshooting](#18-troubleshooting)
19. [Coding conventions](#19-coding-conventions)
20. [Current limitations](#20-current-limitations)
21. [Roadmap](#21-roadmap)
22. [License](#22-license)
23. [Appendix A - I/O ports](#appendix-a-io-ports)
24. [Appendix B - Interrupt vectors](#appendix-b-interrupt-vectors)
25. [Appendix C - Example boot log](#appendix-c-example-boot-log)

---

## 1. Overview

### 1.1 What CORTEX_OS is

CORTEX_OS is an educational operating-system kernel with the following
properties:

- **Architecture:** x86-64, long mode.
- **Boot protocol:** Limine protocol, base revision 5, supplied by either
  Limine (BIOS) or the project's own UEFI loader.
- **Kernel model:** higher-half, monolithic kernel.
- **Language:** freestanding C11 (`gnu11`) plus x86-64 assembly.
- **Build output:** an ELF64 kernel, a PE32+ UEFI application, and a hybrid
  BIOS/UEFI ISO.
- **Runtime dependencies:** none; no libc, no external allocator, no runtime
  library.
- **Primary diagnostics:** COM1 serial output.
- **Visual output:** a boot screen followed by a framebuffer text console.
- **Programs:** freestanding ELF64 executables loaded from a tar initramfs and
  run in ring 3 with `argc`/`argv`.

### 1.2 Current status

Implemented:

- Two boot paths: Limine for BIOS, a custom EFI loader for UEFI, both using
  the Limine protocol
- Higher-half linker layout and a kernel-built PML4 (CR3 switch)
- Serial diagnostics, including a polling receive path for headless input
- GDT with kernel descriptors, ring-3 descriptors, and a 64-bit TSS
- IDT with exception and IRQ stubs, including ring-3 fault isolation
- 8259 PIC remapping and PIT timer interrupt (~18.2 Hz)
- PS/2 keyboard scancode decoding and an IRQ-fed input queue
- Refcounted bitmap physical memory manager with allocation, freeing,
  contiguous/aligned allocation, and accounting
- Tiny kernel heap (`kmalloc`/`kzalloc`/`kfree`/`krealloc`) plus fixed-size
  slab caches (`kernel/slab.c`) for small kernel objects
- 4-level paging: 4 KiB mappings, 2 MiB / 1 GiB huge-page mappings with
  splitting, arbitrary PML4s, user mappings, translation lookups, empty
  page-table reclamation, accessed/dirty-bit control, and per-process address
  spaces
- Demand paging through a page-fault handler, process VMAs, anonymous
  `mmap`/`munmap`, `brk` heap growth/shrink, a growable user stack with a
  guard page, and per-process page accounting and limits
- Copy-on-write page primitives (`PTE_COW`, frame reference counts,
  `vmm_break_cow`) ready for a future `fork()`
- ELF64 program loader with `PT_LOAD` mapping and `.bss` handling
- Tar initramfs parser and file syscalls backed by it
- SYSCALL/SYSRET user mode with 14 syscalls, an 8-entry fd table per process,
  and `argc`/`argv` on the initial user stack
- Framebuffer rendering with 16/24/32-bpp support
- Boot screen with a two-second delay and a full-screen text console
- Interactive shell with `help`, `clear`, `mem`, `memtest`, `ticks`, `echo`,
  `halt`, `ls`, `cat`, and `run`
- Example user programs: `hello`, `ls`, `cat`, `mem`, `stackguard`
- In-kernel memory self-tests via the `memtest` command (slab, page-table
  reclamation, accessed/dirty bits, huge-page splitting, and COW)

Not implemented:

- Scheduler and multitasking (one program runs at a time)
- Kernel threads, signals, or IPC
- `fork()`/`exec()`, so copy-on-write is a kernel primitive but not yet
  user-visible
- cellFS - the planned, deliberately simple custom filesystem (the initramfs is read-only and in RAM)
- ACPI, APIC/IOAPIC, SMP, and multicore support
- Networking
- Arrow-key line editing and command history
- Automated CI tests (only the in-kernel `MEMTEST` self-tests)

### 1.3 Design constraints

The code favors clarity over abstraction. In particular:

- There is no hardware abstraction layer and no generic driver model.
- The kernel heap is deliberately primitive; fixed-size static arrays are
  still used where practical.
- All code assumes a single CPU, and there is no preemption of user programs.
- The build targets x86-64 Linux hosts using the host `gcc` and `ld`.
- User programs are freestanding ELF64 files with no libc; they use the small
  syscall layer in `programs/lib/sys.h`.

These constraints are intentional for a learning kernel. They keep the boot
path short and make each subsystem readable in isolation.

---

## 2. Requirements and build environment

### 2.1 Host requirements

The build is performed on an x86-64 Linux host:

- `gcc` with x86-64 code generation
- `ld`
- `make`
- `xorriso`
- `mtools` (`mformat`, `mmd`, `mcopy`) for the FAT EFI system partition
- `tar` and `truncate` (coreutils) for the initramfs and ESP image
- Limine binaries from the repository's `limine/` directory

For emulation:

- `qemu-system-x86_64`
- OVMF firmware files for the UEFI target

For debugging:

- `gdb`
- binutils (`objdump`, `readelf`, `nm`, `addr2line`)

No cross-compiler is required because the host is already x86-64. The compiler
is invoked with `-ffreestanding`, so it does not link against the host libc.
The EFI loader is also built with host `gcc`/`ld`, using the PE/COFF-targeting
`i386pep` linker emulation.

### 2.2 Installing packages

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

Nix package manager:

```bash
nix develop --extra-experimental-features "nix-command flakes"
```

The `run-uefi` target uses this firmware path:

```text
/usr/share/OVMF/OVMF_CODE_4M.fd
```

and copies `/usr/share/OVMF/OVMF_VARS_4M.fd` into `build/` (the code image is
read-only, so a writable variable store is needed). If your distribution stores
OVMF elsewhere, set the `OVMF_DIR` environment variable.

### 2.3 Repository-provided Limine files

The following files are vendored:

```text
limine/limine                 # limine host utility
limine/limine-bios.sys        # BIOS stage 2
limine/limine-bios-cd.bin     # BIOS CD boot record
limine/limine-uefi-cd.bin     # UEFI CD boot image (kept for reference)
limine/BOOTX64.EFI            # x86-64 UEFI loader (kept for reference)
```

The build does not require a system-wide Limine installation. On BIOS, Limine
loads the kernel and the initrd module. On UEFI, our own `BOOTX64.EFI` is used
instead; the vendored Limine EFI files are retained but are not the boot path.
The vendored files retain their upstream license at `limine/LICENSE`.

---

## 3. Repository layout

```text
cortex_os/
|-- Makefile                 # compile, link, ISO, program, and QEMU targets
|-- linker.ld                # higher-half ELF layout
|-- limine.conf              # Limine boot menu entry (BIOS)
|-- initrd.tar               # generated ustar archive (kernel-built)
|-- README.md                # project overview and quick start
|-- README.programs.md       # user-program guide and syscall ABI
|-- documentation.md         # this document
|-- LICENSE                  # MIT license
|-- kernel/
|   |-- main.c               # kmain, Limine requests, console, shell, run_program
|   |-- serial.c/.h          # COM1 driver (output + polling receive)
|   |-- io.h                 # inline port I/O helpers
|   |-- gdt.c/.h             # GDT, TSS, IST stacks
|   |-- idt.c/.h             # IDT, PIC, PIT tick counter, exception handling
|   |-- keyboard.c/.h        # PS/2 scancode decoding and input queue
|   |-- interrupts.S         # descriptor loaders and interrupt entry stubs
|   |-- pmm.c/.h             # bitmap physical memory manager
|   |-- vmm.c/.h             # page tables, huge pages, COW, address spaces
|   |-- kmalloc.c/.h         # tiny kernel heap
|   |-- slab.c/.h            # fixed-size slab caches
|   |-- memtest.c/.h         # kernel memory self-test command
|   |-- elf.c/.h             # ELF64 program loader
|   |-- initrd.c/.h          # ustar initramfs parser
|   |-- process.c/.h         # current process, VMAs, fds, accounting
|   |-- syscall.c/.h         # syscall dispatcher, user checks, MSR setup
|   |-- syscall_stubs.S      # SYSCALL entry, ring-3 transition, fault return
|   |-- console.h            # kputchar declaration
|   |-- user_hello.S         # legacy raw-blob ring-3 test program
|   |-- user_badread.S       # legacy raw-blob fault test program
|   |-- limine.h             # vendored Limine protocol definitions
|   `-- font8x8.h            # public-domain 8x8 bitmap font
|-- efi/
|   |-- main.c               # custom UEFI bootloader
|   `-- uefi.h               # minimal UEFI types and protocols
|-- programs/
|   |-- crt0.S               # user _start -> main(argc, argv) (shared)
|   |-- linker.ld            # user ELF layout at 0x400000 (shared)
|   |-- lib/sys.h            # syscall wrappers and string helpers (shared)
|   |-- c/
|   |   |-- hello.c          # example program (prints arguments)
|   |   |-- ls.c             # example program (uses list/stat syscalls)
|   |   |-- cat.c            # example program (uses open/read/close syscalls)
|   |   |-- nullfault.c      # NULL-pointer dereference test
|   |   |-- prot.c           # memory protection test
|   |   |-- protfault.c      # protection fault test
|   |   |-- mem.c            # brk/mmap/munmap/stack-growth test
|   |   |-- monitor.c        # live resource monitor (sysinfo/getchar)
|   |   `-- stackguard.c     # stack guard-page fault test
|   `-- asm/
|       |-- edit.S           # 288-byte assembly editor (getchar/save)
|       `-- asmfetch.S       # raw-text system info port (sysinfo)
|-- initrd/                  # source files packed into the initramfs
|   |-- hello.txt
|   |-- notes.txt
|   `-- second.txt
|-- limine/                  # vendored Limine source and binaries
|-- old/                     # original 16-bit real-mode experiments
|-- build/                   # generated build output, git-ignored
|-- .gitignore               # ignores build/ and *.o
|-- flake.nix                # optionally get dependencies via Nix
`-- flake.lock               # pins Nix's packages
```

The `old/` directory is not compiled. It preserves the earlier BIOS boot-sector
experiments that predate the move to Limine and long mode. The `kernel/user_*.S`
files are likewise legacy: they are raw blobs linked into the kernel for
reference; normal programs are built from `programs/` and loaded as ELF files.

---

## 4. Build system

### 4.1 Make targets

| Target | Description |
| --- | --- |
| `make` / `make all` | Build `build/cortex.iso` (kernel, programs, initrd, ESP, ISO) |
| `make clean` | Remove the entire `build/` directory |
| `make run` | Boot the ISO in QEMU with BIOS firmware (Limine) |
| `make run-uefi` | Boot the ISO in QEMU with OVMF and the custom EFI loader |
| `make test-uefi` | Headless OVMF smoke test (`-display none`, 30-second timeout) |

### 4.2 Compiler and linker flags

The kernel is compiled with:

```make
CFLAGS := -std=gnu11 -O2 -g \
          -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
          -mno-red-zone -mcmodel=kernel -mgeneral-regs-only \
          -Wall -Wextra -Ikernel
```

| Flag | Purpose |
| --- | --- |
| `-std=gnu11` | C11 with GNU extensions |
| `-O2` | Optimization |
| `-g` | Debug symbols in `kernel.elf` |
| `-ffreestanding` | Do not assume a hosted C environment |
| `-fno-stack-protector` | No stack-canary runtime is available |
| `-fno-pic`, `-fno-pie` | Kernel is linked at a fixed higher-half address |
| `-mno-red-zone` | Interrupts may use the stack below `rsp` |
| `-mcmodel=kernel` | Kernel code model for addresses above 2 GiB |
| `-mgeneral-regs-only` | Do not emit SSE/AVX state usage before FPU setup |
| `-Wall -Wextra` | Enable warnings |
| `-Ikernel` | Resolve kernel headers |

Linking uses `-nostdlib -static -T linker.ld -z max-page-size=0x1000`.

The **EFI application** uses separate flags:

```make
EFI_CFLAGS  := -std=gnu11 -O2 -g -Wall -Wextra \
               -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
               -mno-red-zone -mcmodel=large -fno-ident \
               -fno-asynchronous-unwind-tables -Ikernel -Iefi
EFI_LDFLAGS := -nostdlib -mi386pep --subsystem 10 --image-base 0x1000000 \
               --enable-reloc-section -e efi_main
```

`-mcmodel=large` makes gcc emit absolute 64-bit symbol references, which GNU
ld records as PE base relocations (`.reloc` section), so firmware can relocate
the image wherever it loads it. `-mi386pep --subsystem 10` produces a PE32+
EFI application. `-fno-ident` and `-fno-asynchronous-unwind-tables` avoid
sections that would sit below the image base or are unnecessary.

**User programs** use:

```make
PROG_CFLAGS := -std=gnu11 -O2 -g -Wall -Wextra \
               -ffreestanding -fno-stack-protector -fno-pic -fno-pie -no-pie \
               -mno-red-zone -nostdlib -Iprograms/lib
```

They are linked with `-T programs/linker.ld -z max-page-size=0x1000` together
with `programs/crt0.S`. C sources under `programs/c/` and assembly sources under
`programs/asm/` are discovered with `$(wildcard ...)`, so adding a file to
either directory is enough to build it.

### 4.3 Object files

The kernel `OBJS` list is explicit and must be updated when adding a source:

```make
OBJS := $(BUILD)/main.o $(BUILD)/serial.o $(BUILD)/gdt.o \
        $(BUILD)/idt.o $(BUILD)/interrupts.o $(BUILD)/pmm.o \
        $(BUILD)/keyboard.o $(BUILD)/vmm.o $(BUILD)/syscall.o \
        $(BUILD)/syscall_stubs.o $(BUILD)/user_hello.o \
        $(BUILD)/user_badread.o $(BUILD)/initrd.o $(BUILD)/elf.o \
        $(BUILD)/kmalloc.o $(BUILD)/process.o
```

The C pattern rule depends on all `kernel/*.h` files, so editing a header
rebuilds all C objects.

### 4.4 Initramfs and ESP construction

1. C sources under `programs/c/` and assembly sources under `programs/asm/`
   are compiled to `build/programs/<name>`.
2. `build/initrd_stage/` is populated from `initrd/` plus the compiled programs
   under `bin/`.
3. `tar --format=ustar -cf initrd.tar -C build/initrd_stage .` creates the
   archive at the repository root (a dependency of the ISO).
4. `build/esp.img` is a 1440 KiB FAT12 image created with `truncate` +
   `mformat`, containing:
   - `/EFI/BOOT/BOOTX64.EFI` - our loader
   - `/kernel.elf` - the kernel image
   - `/initrd.tar` - the archive

### 4.5 ISO construction

The ISO target:

1. Creates `build/iso/boot/limine/` and `build/iso/EFI/BOOT/`.
2. Copies the kernel to both `/boot/kernel` and `/kernel.elf`.
3. Copies `limine.conf`, `limine-bios.sys`, and `limine-bios-cd.bin` into
   `/boot/limine/`.
4. Copies `build/esp.img` to `/boot/esp.img` and uses it as the El Torito EFI
   boot image (`--efi-boot boot/esp.img`).
5. Copies `build/BOOTX64.EFI` to `/EFI/BOOT/BOOTX64.EFI` and `initrd.tar` to
   both `/boot/initrd.tar` and `/initrd.tar`.
6. Runs `xorriso` to create a hybrid ISO, then `limine bios-install` for BIOS.

The result is `build/cortex.iso`, bootable on BIOS (Limine) and UEFI (custom
loader).

### 4.6 Build outputs

| File | Purpose |
| --- | --- |
| `build/kernel.elf` | Linked kernel with symbols |
| `build/BOOTX64.EFI` | Custom UEFI loader (PE32+) |
| `build/esp.img` | FAT image with loader, kernel, initrd |
| `build/programs/*` | Compiled user programs (ELF64) |
| `build/initrd_stage/` | Staging tree for the archive |
| `initrd.tar` | ustar archive at the repository root |
| `build/cortex.iso` | Bootable hybrid ISO |
| `build/iso/` | ISO staging tree |

`build/` is ignored by git.

### 4.7 Clean rebuild

```bash
make clean
make
```

A clean build is the simplest way to rule out stale objects after changing
flags or adding a program.

---

## 5. Boot process

### 5.1 BIOS: Limine

`limine.conf` contains:

```text
/CORTEX_OS
    protocol: limine
    path: boot():/boot/kernel
    module_path: boot():/boot/initrd.tar
```

Limine loads the kernel ELF, loads the initrd as a module, prepares the memory
map, framebuffer, HHDM, and executable address responses, and jumps to `kmain`.

### 5.2 UEFI: the custom EFI loader

`efi/main.c` is a real UEFI application entered at `efi_main(ImageHandle,
SystemTable)` with the Microsoft x64 ABI (`EFIAPI`). Its sequence:

1. Locate the **loaded image protocol** for itself, then **Simple File System**
   on the image's device handle, and open the volume.
2. Read `\kernel.elf` and `\initrd.tar` from the FAT volume. File sizes are
   obtained with `GetInfo` using the `EFI_FILE_INFO` GUID.
3. Load the kernel ELF: compute the span of its `PT_LOAD` segments, allocate
   contiguous physical pages, zero them, copy each segment to
   `phys_base + (p_vaddr - min_vaddr)`.
4. Query the **Graphics Output Protocol** for the current framebuffer
   (base, size, resolution, pitch, 32-bpp pixel format).
5. Query the EFI memory map.
6. Build page tables:
   - identity map 0-4 GiB with 2 MiB pages so the loader keeps executing;
   - map the kernel image at its higher-half virtual base with **4 KiB pages**
     (the physical base is only page-aligned);
   - HHDM-map usable RAM, the initrd, and the framebuffer with 2 MiB pages.
7. Fill static Limine response structures (HHDM, executable address, module,
   memory map, framebuffer) and patch the kernel image's request structures.
   Each request struct is `id[4]`, `revision`, `response`; the response pointer
   lives at **offset 40** and is written as HHDM offset + physical address of
   the static response.
8. Perform the base-revision handshake: find `LIMINE_BASE_REVISION`'s magic,
   write 5 into word 1 and 0 into word 2 (meaning "supported").
9. Allocate a 64 KiB kernel stack, then call `ExitBootServices` with a freshly
   refreshed map key (retried up to 8 times).
10. Hand off with `IRETQ`, using clean `RFLAGS = 0x2` (IF/TF/DF clear), the
    firmware's current 64-bit CS/SS selectors, `RSP` = HHDM virtual address of
    the stack, and `RIP` = the kernel's virtual entry point. CR3 is loaded from
    the freshly built PML4 just before the `iretq`.

No firmware calls are made after `ExitBootServices`. The loader's own code,
responses, and stack all live in memory that the kernel's HHDM maps.

### 5.3 Linker layout

`linker.ld` defines four loadable program headers (`requests`, `text`,
`rodata`, `data`) and starts at `0xffffffff80000000`. The `.limine_requests`
section is first because bootloaders scan the loaded image for the request
markers. It exports `__text_start/end`, `__rodata_start/end`, and
`__data_start/end` for the kernel's page-table setup. `.eh_frame` and notes are
discarded.

### 5.4 Limine requests

`kernel/main.c` declares, with `used`/section attributes:

| Request | Purpose |
| --- | --- |
| Base revision (5) | Protocol version handshake |
| Module | Receives the initrd archive |
| Framebuffer | Address, dimensions, pitch, bpp |
| Memory map | Physical regions and types |
| HHDM | Higher-half direct map offset |
| Executable address | Kernel physical/virtual base |

`LIMINE_BASE_REVISION_SUPPORTED()` must be true; otherwise the kernel halts.
Requests are `volatile` because the bootloader writes the responses.

### 5.5 `kmain` boot sequence

1. Initialize COM1 serial and print the entry message.
2. Verify the base revision.
3. Load the GDT; set TSS `rsp0`/`ist1` and `iopb_offset`.
4. Initialize the keyboard queue.
5. Initialize the IDT, remap the PIC, disable the local APIC, enable IRQs.
6. Dump the memory map over serial.
7. Initialize the PMM; run a small allocation/free/reuse test.
8. Capture HHDM offset, kernel physical/virtual base; initialize the heap.
9. Parse the initrd module (first module) with `initrd_init()`.
10. Copy the framebuffer struct into kernel `.bss` (the bootloader's copy is
    not guaranteed mapped after the CR3 switch).
11. Build the kernel's own PML4 (`vmm_kernel_init`), switch CR3 with interrupts
    disabled, re-enable them, and record `kernel_pml4_phys`.
12. Initialize the SYSCALL MSRs.
13. Re-run a mapping test on the new tables (`0xFFFF900000000000`,
    `0xCAFEBABE`), dump walks, and check the `&kmain` physical-address formula
    `phys = virt - virtual_base + physical_base`.
14. Program PIT channel 0 and draw the boot screen.
15. Wait ~36 PIT ticks (~2 s) and check that ticks advanced.
16. Clear the screen, initialize the console, print boot status and prompt.
17. Run `/bin/hello` from the initrd as a user-mode selftest.
18. Loop: drain keyboard and serial input, dispatch commands, `hlt`.

The order matters: serial first; GDT before IDT; keyboard queue before IRQs are
enabled; framebuffer values captured before CR3 switch; kernel page tables map
the HHDM so the stack, responses, initrd, and framebuffer remain reachable.

### 5.6 Why higher half?

Linking at `0xffffffff80000000` leaves the lower half for user processes,
matches `-mcmodel=kernel`, and is supported by both bootloaders. Both paths
provide an HHDM (offset `0xffff800000000000`) so the kernel can reach physical
memory through a linear mapping without identity-mapping it into user space.

---

## 6. Serial console

### 6.1 Hardware

COM1 at `0x3F8`, 38400 baud, 8N1. Initialization configures the divisor latch,
FIFOs, and modem control; see `kernel/serial.c`.

### 6.2 API

```c
void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);
void serial_write_hex(uint64_t value);
void serial_poll(void);
bool serial_getchar(char *out);
```

`serial_putc()` polls the transmit holding register. `serial_write()` converts
`\n` to `\r\n`. `serial_write_hex()` prints `0x` followed by 16 uppercase hex
digits. `serial_poll()` reads any received bytes into a 256-byte ring buffer;
`serial_getchar()` drains it. The main loop polls it so commands can be typed
over serial in headless QEMU runs - this is how the automated checks work.

### 6.3 Limitations

The driver is polled, with no interrupts and no flow control. It is a
diagnostic and command channel, not a general serial subsystem.

---

## 7. Global Descriptor Table

### 7.1 Layout

`kernel/gdt.c` builds **seven** descriptors (`GDT_ENTRIES = 7`):

| Index | Selector | Descriptor | Privilege |
| --- | --- | --- | --- |
| 0 | `0x00` | Null | - |
| 1 | `0x08` | Kernel code | Ring 0 |
| 2 | `0x10` | Kernel data | Ring 0 |
| 3 | `0x18` (`0x1B` with RPL 3) | User data | Ring 3 |
| 4 | `0x20` (`0x23` with RPL 3) | User code | Ring 3 |
| 5-6 | `0x28` | 64-bit TSS (two slots) | Ring 0 |

The unusual user ordering (data before code) is deliberate: `sysretq` loads
`SS = 0x18 | 3 = 0x1B` and `CS = 0x20 | 3 = 0x23` from the `STAR` MSR, which is
programmed accordingly in `syscall_init()`.

Kernel and user code/data descriptors use a `0xFFFFF` limit with 4 KiB
granularity and the long-mode flag on code descriptors. In long mode, segment
bases are ignored and the address space is flat.

### 7.2 TSS and stacks

The TSS spans two GDT slots because a 64-bit TSS base uses bits 32-63 from the
second slot. Its fields are filled by `kmain`:

- `rsp0` = `gdt_get_rsp0_top()` - kernel stack used on ring-0 entry via
  SYSCALL (the stack in `syscall_stubs.S`, 16 KiB).
- `ist1` = `gdt_get_ist1_top()` - separate 16 KiB IST stack for double faults.
- `iopb_offset` = `sizeof(struct tss)` - no I/O bitmap.

`gdt_init()` calls `gdt_load()` (assembly), which does `lgdt`, reloads data
segments with `0x10`, and performs a far return to reload `CS` with `0x08`.
`ltr` loads the TSS selector.

---

## 8. Interrupts and exceptions

### 8.1 IDT layout

`kernel/idt.c` defines a 256-entry IDT (16-byte gates): offset low/middle/high,
selector `0x08`, IST index, flags `0x8E` (present, DPL 0, 64-bit interrupt
gate). Vectors 0-31 are CPU exceptions, 32-47 are remapped PIC IRQs; the rest
are zeroed.

Most gates use IST 0; double fault (8), NMI (2), and machine check (18) use IST
slots pointing to the dedicated stack.

### 8.2 Assembly stubs

`kernel/interrupts.S` defines one stub per vector using `ISR_NOERR` (pushes a
dummy error code and vector) or `ISR_ERR` (CPU already pushed an error code).
`isr_common` saves `rax`, `rbx`, `rcx`, `rdx`, `rsi`, `rdi`, `rbp`, `r8`-`r15`,
passes the stack pointer to `isr_dispatch`, restores registers, drops the
vector/error slots, and `iretq`s. `idt.h` mirrors this as `struct
interrupt_frame`.

### 8.3 PIC, APIC, PIT, and keyboard

The 8259 PIC is remapped to vectors 32-39 (master) and 40-47 (slave). Only
IRQ0 (timer) and IRQ1 (keyboard) are unmasked (`0xFC` / `0xFF`). EOI goes to the
slave for vectors >= 40, then always to the master. The local APIC is disabled
via `IA32_APIC_BASE` so the legacy PIC delivery path works.

PIT channel 0 uses command `0x36` (mode 3, lobyte/hibyte, binary) and divisor 0
(65536), giving ~18.2 Hz. IRQ0 increments a `volatile uint64_t` counter exposed
by `timer_ticks()`. The boot-screen delay waits 36 ticks.

IRQ1 passes `inb(0x60)` to `keyboard_handle_scancode()`. `kernel/keyboard.c`
decodes PS/2 set 1, tracks shift/caps-lock, handles backspace/tab/enter, and
ignores `0xE0` extended keys. Decoded bytes enter a 128-byte ring buffer; the
main loop drains them with `keyboard_getchar()` and performs all drawing in
normal context.

### 8.4 Exceptions and ring-3 faults

`exception_halt()` disables interrupts, reads CR2 for page faults, prints the
name, vector, RIP, error code, RSP, CS, RFLAGS (and CR2/cause for page faults)
over serial, then:

- For a ring-3 page fault (vector 14, `frame->cs & 3 != 0`), it first asks
  `process_handle_page_fault()`. If the fault is a demand-paging, stack-growth,
  or COW write fault inside a valid VMA, the handler maps or copies the page
  and `exception_halt()` returns so `iretq` retries the faulting instruction.
- If a fault from ring 3 cannot be resolved, it **kills the user process**
  instead of halting the kernel: the interrupt frame is rewritten so `iretq`
  returns to kernel mode at `user_fault_return` (CS `0x08`, RFLAGS `0x202`,
  RSP at the syscall stack), which switches CR3 back and returns to
  `run_program()`'s caller. The serial log shows `USER PROCESS KILLED`.
- Otherwise (kernel fault) it halts forever.

There is no general recoverable exception mechanism or signal delivery beyond
the user page-fault handler for demand paging and copy-on-write.

---

## 9. Physical memory manager

### 9.1 Model

One bit per 4 KiB frame; `1` = used/reserved, `0` = free. Frame address =
`frame * 4096`. The bitmap lives in physical RAM and is accessed through the
HHDM (`bitmap_phys + hhdm_offset`). `kernel/pmm.c` keeps `top_adress`,
`frame_count`, `bitmap_bytes`, `bitmap`, `bitmap_phys`, `free_frames`, and a
`uint16_t` reference-count table used by shared mappings and copy-on-write.

### 9.2 Initialization

`pmm_init(mm, hhdm_offset)`:

1. Find the highest end among `LIMINE_MEMMAP_USABLE` entries.
2. Compute `frame_count = top / 4096` and `bitmap_bytes = (frames + 7) / 8`.
3. Place the bitmap at the first usable region >= 1 MiB large enough to hold it.
4. Mark every frame used, then clear bits for frames in usable regions
   (rounding the base up and the end down to frame boundaries, clamped to
   `frame_count`).
5. Re-reserve the bitmap's own frames and frame 0.
6. Reserve a contiguous run of frames for the per-frame refcount table
   (`frame_count * 2` bytes), initialize allocated frames to 1 and free
   frames to 0.
7. Count free frames and print the summary.

### 9.3 Helpers and API

`bitmap_set/clear/test` are `static inline` and **bounds-check** every frame
index against `frame_count`, logging `PMM: frame index out of range` if a
caller passes a bad frame instead of writing past the bitmap. `bitmap_test()`
treats out-of-range frames as "in use". Public API:

```c
uint64_t pmm_alloc_frame(void);    /* lowest free frame, 0 on OOM */
uint64_t pmm_alloc_contiguous(uint64_t count);
uint64_t pmm_alloc_contiguous_aligned(uint64_t count, uint64_t alignment);
void pmm_free_frame(uint64_t phys); /* drops one ref; frees at zero */
bool pmm_ref_frame(uint64_t phys);  /* add a reference to a live frame */
uint16_t pmm_frame_refcount(uint64_t phys);
uint64_t pmm_free_count(void);
uint64_t pmm_total_frames(void);    /* frames tracked in the bitmap */
uint64_t pmm_used_frames(void);     /* total - free */
bool pmm_is_frame_free(uint64_t phys);
void pmm_assert_consistent(void);   /* logs if cached count != bitmap count */
```

The allocator is linear-scan, not thread-safe, and does not zero frames -
callers (VMM page tables, heap, slab, ELF loader, user stack) zero what they
need. `pmm_free_frame()` decrements the frame's reference count and only
clears the bitmap bit when it reaches zero; double frees are rejected.
Contiguous allocation finds a free run `count` frames long; the aligned
variant additionally requires the physical base to be a power-of-two multiple
of `alignment` (used for 2 MiB / 1 GiB huge pages).

### 9.4 Boot-time exercise

`kmain` allocates frames `a`, `b`, `c`, frees `b`, then allocates `d`, which
reuses `b`'s address. The printed values illustrate the linear allocator.

---

## 10. Kernel heap

### 10.1 Purpose

`kernel/kmalloc.c` gives kernel code variable-sized memory. Without it, every
allocation would need a full frame or a static array. It backs the process fd
table's path copies and the `argc`/`argv` image built for new programs.

### 10.2 Implementation

- Initialized once by `kmalloc_init(hhdm_offset)` in `kmain`.
- Fresh memory comes from `pmm_alloc_frame()`; the whole 4 KiB frame is zeroed
  and accessed through the HHDM.
- Each allocation has a 32-byte header (`magic`, `size`, `next`, reserved),
  so payloads are 16-byte aligned.
- `kmalloc()` first searches a first-fit free list; a fitting block is split
  when the remainder can hold a header plus 16 bytes. Otherwise a pointer is
  bumped through the current page, taking a new frame when exhausted.
- `kfree()` validates the magic and pushes the block onto the free list.
- `kzalloc()` zeroes the requested bytes after allocation.
- The free list is kept **sorted by address**. `kfree()` inserts the block in
  order, merges it with adjacent free blocks (coalescing), then checks whether
  any merged block covers an entire heap page. If so, that page is removed
  from the free list and its frame is returned to the PMM with
  `pmm_free_frame()`. If the reclaimed page was the current bump page, the
  bump pointer is reset so the next allocation takes a fresh page.

API: `kmalloc`, `kzalloc`, `kfree`, `krealloc`, `kmalloc_used`,
`kmalloc_free_bytes`, `kmalloc_pages`. `sysinfo` exposes `heap_used` and
`heap_free` to user programs, and the `mem` shell command prints PMM, heap,
and slab statistics.

### 10.3 Slab allocator

`kernel/slab.c` provides fixed-size caches (16, 32, 64, 128, 256, 512, 1024,
and 2048 bytes) for kernel objects. `slab_init(hhdm_offset)` clears the cache
state. Each cache holds a list of whole PMM frames; a slab page starts with a
32-byte header (magic, cache index, in-use count, capacity, list links)
followed by equal-sized slots linked through an embedded free list.
`slab_alloc(size)` pops a zeroed slot from the smallest fitting cache,
growing by one frame if needed; `slab_free(ptr)` validates the header magic and
slot alignment, returns the slot to the free list, and when the last object on
a slab page is freed, unlinks that page and returns its frame to the PMM.
Current users include process VMAs; the `MEMTEST` command verifies alloc/free
and empty-page reclamation.

### 10.4 Limitations

`krealloc` copies into a new block when growing; objects larger than 2048
bytes use `kmalloc`. There are no locks (single CPU, no scheduler yet). A heap
page that still holds at least one live allocation cannot be returned. In
practice the first program launch takes one frame to create the heap page;
later launches reuse it and the PMM free count stays steady (no accumulating
leak).

---

## 11. Virtual memory manager

### 11.1 Flags and helpers

`kernel/vmm.h` defines `PTE_PRESENT`, `PTE_WRITABLE`, `PTE_USER`,
`PTE_ACCESSED`, `PTE_DIRTY`, `PTE_HUGE`, `PTE_COW` (software copy-on-write
marker), `PTE_NX` (only valid with `EFER.NXE`), `PTE_ADDR_MASK`, `PAGE_SIZE`,
`PAGE_SIZE_2M`, `PAGE_SIZE_1G`, and `USER_VMA_LIMIT`
(`0x0000800000000000`). Lower-half addresses belong to user space; the upper
half is kernel space.

### 11.2 Mapping API

- `vmm_init(hhdm)` stores the HHDM offset used to reach page-table frames.
- `vmm_map_in(pml4, virt, phys, flags)` / `vmm_unmap_in(pml4, virt)` operate on
  an arbitrary PML4 (physical address), using the HHDM for the walk.
- `vmm_map_user_in()` is like `vmm_map_in()` but sets `PTE_USER` on **every**
  level of the walk so ring 3 can traverse the tables.
- `vmm_map` / `vmm_unmap` / `vmm_dump` are wrappers for the currently loaded
  CR3 tables.
- `vmm_create_pml4()` allocates one zeroed frame for a new top-level table.
- `vmm_translate_in(pml4, virt, &phys, &flags)` and `vmm_translate(virt, ...)`
  walk the tables and return the leaf PTE (including 2 MiB/1 GiB huge pages).
  These are used by the ELF loader (reuse of already-mapped pages), by the
  argv-image writer, and by syscall user-pointer validation.
- `vmm_map_huge_in(pml4, virt, phys, flags, page_size)` / `vmm_map_huge()`
  install 2 MiB or 1 GiB huge leaves (aligned physical/virtual addresses).
  `vmm_split_huge_in()` / `vmm_split_huge()` refine a 1 GiB page into 2 MiB
  entries and a 2 MiB page into 512 4 KiB entries; mapping, protecting, and
  unmapping a 4 KiB address split covering huge pages automatically.
- `vmm_clear_ad_in()` / `vmm_clear_ad()` clear hardware accessed/dirty bits in
  the leaf entry (and flush the TLB as needed); `vmm_translate()` returns the
  raw leaf flags so callers can inspect `PTE_ACCESSED`/`PTE_DIRTY`.
- `vmm_break_cow_in()` / `vmm_break_cow()` break a `PTE_COW` mapping: if the
  frame reference count is above one, copy the page into a fresh frame, remap
  it writable without `PTE_COW`, and drop the old reference; if the mapping
  was the sole owner, just make it writable.

Leaf permissions can be changed with `vmm_protect_in(pml4, virt, flags)`
(exposed to user programs as the `mprotect` syscall). Unmapping a user-half
page reclaims any now-empty page-table pages (PT, PD, PDPT) back to the PMM;
kernel-half table pages are shared and never reclaimed by an unmap.
`vmm_destroy_address_space()` frees all user-half tables and frames, including
every 4 KiB frame backing a split or unsplit huge page, and honors reference
counts for shared/COW frames. The `MEMTEST` command exercises page-table
reclamation, huge-page split, A/D bit clearing, and COW breaking.

### 11.3 Kernel PML4

`vmm_kernel_init(hhdm, mm, exec_addr)` builds a fresh PML4:

1. Map `.text` as present/read-only/executable, `.rodata` as read-only (+NX
   when available), and `.data`/`.bss` as writable (+NX), using the section
   symbols and `phys = virt - virtual_base + physical_base`.
2. Map the HHDM for memory types that must stay reachable: `USABLE`,
   `BOOTLOADER_RECLAIMABLE`, `EXECUTABLE_AND_MODULES`, `FRAMEBUFFER`, and ACPI
   types. `RESERVED` and `BAD_MEMORY` are skipped (one entry is ~12 GiB).
3. Pre-populate kernel-half PML4 entries 256-511 with empty PDPTs so later
   shallow copies into user address spaces are stable.

`kmain` switches to this PML4 with `cli; mov %cr3; sti`. Per-process PML4s are
created with `vmm_create_address_space()` (zero user half, shallow-copy kernel
half) and destroyed with `vmm_destroy_address_space()` (frees all user-half
tables and leaf frames).

---

## 12. Initramfs (tar archive)

### 12.1 Format

`initrd.tar` is a standard ustar archive built by `tar --format=ustar`. It is
passed as the first Limine module (`module_path` for BIOS, read from the FAT
volume by our EFI loader). `kernel/initrd.c` parses it **zero-copy**: entries
point directly into the module image, which stays reachable through the HHDM.

### 12.2 Parser

`initrd_init(data, size)` walks 512-byte blocks:

- A fully zero block ends the archive.
- The header checksum is verified; octal size fields are parsed (base-256
  encoding is rejected).
- `typeflag` `0`/NUL marks a regular file; `5` (directory) and others are
  skipped.
- Paths are composed from `prefix` + `name` (ustar) and normalized by stripping
  leading `/` and `./`, so both `/bin/hello` and `bin/hello` find the same file.
- Up to 128 files with paths up to 128 characters are stored; data pointers
  are `base + header_offset + 512`.

API: `initrd_init`, `initrd_find(path)`, `initrd_count`, `initrd_at(index)`.

### 12.3 Contents

The default archive holds `hello.txt`, `second.txt`, and compiled programs
under `bin/`. The archive is read-only from the kernel's perspective;
cellFS, the planned custom filesystem, will provide writable files.

### 12.4 cellFS (CELL) - planned design

cellFS (also written CELL) is the project's own from-scratch filesystem for
CORTEX_OS, chosen instead of ext2/ext4. Its primary design goal is KISS:
simple, easy to understand, and free of bloat. It is in the **planning phase
only**, with development currently paused; nothing below is implemented yet.

What is specified:

- **Allocation unit:** a *cell* is 4096 bytes. Storage is managed through an
  allocation bitmap where each bitmap entry corresponds to one cell (the same
  bitmap idea the PMM uses for physical frames).
- **Namespace:** hierarchical, not flat - v1 supports folders/directories.
- **Names:** maximum 16 bytes.
- **Folders:** in v1 a folder is limited to a single cell (4096 bytes).
- **File table entry:** stores the file's length in cells and its exact size
  in bytes.

Exploratory idea (not a commitment): a "core document" format inspired by
TempleOS HolyC documents - one simple text file able to embed images, code,
sound, and similar content.

Deliberately **not specified** (do not assume any of these): on-disk layout
(such as superblock or bitmap placement), the file table structure beyond the
two fields above, timestamps, permissions, and any journaling or consistency
mechanism. There is also no plan for a generic VFS layer; cellFS is meant to
be used directly.

---

## 13. ELF64 program loader

### 13.1 Validation

`elf_present(image, size)` checks the ELF magic, ELFCLASS64, little-endian,
`EM_X86_64`, and `ET_EXEC`/`ET_DYN`. `elf_load(pml4, image, size, hhdm, &entry)`
then checks the program header table.

### 13.2 Loading

For each `PT_LOAD` with `p_memsz > 0`:

1. Validate `p_filesz <= p_memsz`, file bounds, and that
   `[p_vaddr, p_vaddr + p_memsz)` lies entirely in user space.
2. Compute page-aligned start/end. Leaf flags are `PTE_USER` plus `PTE_WRITABLE`
   if `PF_W`, and `PTE_NX` if not `PF_X` (only when `EFER.NXE` is set).
3. For each page: if a page is already mapped (segments sharing a page), reuse
   its frame; otherwise allocate, zero, and `vmm_map_user_in()` it.
4. Copy the file-backed bytes from `image + p_offset`; the zeroed frame covers
   `.bss` and any tail padding.
5. Validate that `e_entry` falls inside some loaded segment, then return it.

Programs are linked at `0x400000` by `programs/linker.ld`, with `-z
max-page-size=0x1000` so segments stay 4 KiB-aligned and the archive stays
small.

---

## 14. User mode and syscalls

### 14.1 SYSCALL setup

`syscall_init()` programs:

- `EFER.SCE` - enable SYSCALL/SYSRET (LME/NXE preserved).
- `MSR_STAR` - kernel CS/SS `0x08`/`0x10` on entry; `sysretq` returns to user
  CS/SS `0x23`/`0x1B`.
- `MSR_LSTAR` - `syscall_entry`.
- `MSR_SFMASK` - mask IF, DF, TF on entry (`0x700`).

### 14.2 Assembly paths (`kernel/syscall_stubs.S`)

- **`syscall_entry`**: saves the user RSP, switches to the kernel stack, saves
  registers, converts the SYSCALL argument layout into the C calling
  convention, calls `syscall_dispatch`. A normal return restores registers and
  `sysretq`s. A return of `SYSCALL_RESULT_EXIT` (-2) restores kernel RSP/CR3,
  re-enables interrupts, and `ret`s to `run_program()`'s caller.
- **`enter_ring3`**: builds an IRETQ frame (SS `0x1B`, user RSP, RFLAGS
  `0x202`, CS `0x23`, RIP = program entry), switches CR3 to the user PML4, and
  `iretq`s into ring 3.
- **`user_fault_return`**: entered when `exception_halt()` kills a faulting
  user program; restores kernel CR3/RSP and returns to the same caller.

All of this is single-process: one `kernel_rsp_save`, one `kernel_pml4_save`,
and one user PML4 (`g_user_pml4`, kept in `.data` so an IRQ in the exit path
cannot overwrite a stack local).

### 14.3 Syscall ABI

`RAX` = number, `RDI`/`RSI`/`RDX` = arguments (a fourth would be `R10`);
`RCX`/`R11` are clobbered. Return value in `RAX`. `RAX` must be an **output**
constraint in the user's inline asm because `syscall` overwrites it.

| # | Name | Arguments | Returns |
| --- | --- | --- | --- |
| 0 | `exit` | exit code | does not return |
| 1 | `putchar` | char value | 0 |
| 2 | `write` | buffer, length | bytes written or -1 |
| 3 | `open` | path | fd (0-7) or -1 |
| 4 | `read` | fd, buffer, length | bytes read (0 = EOF) or -1 |
| 5 | `close` | fd | 0 or -1 |
| 6 | `list` | index, buffer, length | path length or -1 |
| 7 | `stat` | path, size pointer | 0 or -1 |
| 8 | `mprotect` | addr, len, PROT_* flags | 0 or -1 |
| 9 | `getchar` | - | next char, or -1 if none waiting |
| 10 | `save` | fd, buffer, length | 0 or -1 |
| 11 | `sysinfo` | buffer, size | 0 or -1 |
| 12 | `brk` | new break address (0 = query) | current/new break or -1 |
| 13 | `mmap` | addr, length, PROT_* flags | mapped address or -1 |
| 14 | `munmap` | addr, length | 0 or -1 |

`sysinfo` copies a `struct cortex_sysinfo` into the user buffer. The first 104
bytes are the original v1 layout (ticks, PMM frame counts, kernel name, CPU
brand from `cpuid`); newer fields are appended: `heap_used` and `heap_free`
(kmalloc bytes) plus `proc_pages` and `proc_page_limit`. Callers must pass at
least 104 bytes; sizes between 104 and 136 copy only that prefix, so the
assembly `asmfetch` port (104 bytes) is unchanged, while C callers using
`programs/lib/sys.h` receive the full 136-byte struct.
`brk` grows or shrinks the process heap VMA and unmaps pages when shrinking.
`mmap` creates an anonymous private VMA (address 0 lets the kernel choose an
address in the mmap region) whose pages are allocated lazily; `munmap` removes
VMAs, splits partially covered ones, and frees any mapped pages.

`getchar` polls the PS/2 keyboard queue and then COM1; `save` overwrites an
open initrd file in memory (up to its 512-byte tar block). `putchar('\b')`
erases on the console instead of drawing a glyph.

`programs/lib/sys.h` provides inline wrappers and helpers (`sys_puts`,
`sys_putu64`, `sys_strlen`).

### 14.4 User pointer validation

`kernel/syscall.c` never trusts a user pointer. `user_range_ok()` calls
`process_ensure_page()` for every page in the range, which validates the
address against the process's VMAs, demand-faults missing pages, breaks
copy-on-write mappings, and requires user access (and writability for writes).
`copy_from_user()`/`copy_to_user()` then copy through static 512-byte scratch
buffers. `user_path()` copies a NUL-terminated path into a 256-byte static
buffer one byte at a time, validating each page. Bad or out-of-VMA pointers
return -1 instead of faulting the kernel. `mprotect` uses
`user_range_mapped()` so a page made `PROT_NONE` can later be restored.
SMAP/SMEP are not enabled by this kernel.

### 14.5 Process state

`kernel/process.c` defines `struct process g_process`:

```c
struct process {
  uint64_t pml4;                     /* current user PML4 */
  struct proc_fd fds[PROC_MAX_FDS];  /* 8 slots: file, offset, heap path */
  uint64_t exit_code;
  int exited;
  uint64_t pages_mapped;             /* accounted user pages */
  uint64_t page_limit;               /* PROC_PAGE_LIMIT = 16384 (64 MiB) */
  uint64_t brk;                      /* current program break */
  uint64_t mmap_next;                /* next mmap hint address */
  struct vma *vmas;                  /* slab-allocated VMA list */
};
```

`process_init(pml4)` clears fds, accounting, and VMAs, sets `brk` to
`USER_HEAP_BASE` (`0x10000000`) and `mmap_next` to `USER_MMAP_BASE`
(`0x30000000`), and installs the initial heap VMA. `process_setup_stack()`
registers the grow-down stack VMA with its minimum address (guard page below
it). `process_destroy()` frees all fd path copies and all slab-allocated VMAs
when the program exits or faults.

`process_reserve_page()` / `process_release_page()` maintain the per-process
page count; the ELF loader, initial stack mapping, and demand-paging path use
them, and `process_ensure_page()` / `process_handle_page_fault()` enforce the
limit. VMA helpers implement `process_brk()`, `process_mmap()`, and
`process_munmap()`; demand faults allocate a zeroed frame, map it with the
VMA's protection, grow the stack VMA downward if needed, and count the page.
User page faults with bit 2 set (user mode) are offered to
`process_handle_page_fault()` by `exception_halt()`: not-present faults map
pages inside a VMA, present write faults with `PTE_COW` break the mapping, and
unmapped or out-of-VMA faults still kill the program.

`process_open/read/save/close/list/stat` implement the file syscalls over the
initrd table. A fd holds a pointer to an initrd entry, a read offset, and a
heap-allocated path copy. `process_save()` writes through that pointer into
the file's tar data block in RAM. At most 8 files can be open at once.

This is an intentionally minimal "process": no PID, saved registers, queues,
or scheduler. With preemption, this struct would become a real PCB.

### 14.6 Running a program

The shell's `run` command tokenizes the line into `argv` (case-insensitive
command name, but paths keep their case) and calls `run_program(argc, argv)`:

1. Look up the ELF file in the initrd; validate it.
2. `vmm_create_address_space()` + `process_init()`.
3. `elf_load()` maps the segments (accounting each mapped page); 16 zeroed
   pages are mapped as the initial user stack just below `USER_VMA_LIMIT`, and
   a grow-down stack VMA lets the page-fault handler extend the stack to 64
   pages total. The page just below that limit is an unmapped guard page.
4. An `argc`/`argv`/`envp` image is built in a heap buffer and copied to the
   top of the stack: `[argc][argv[0..n-1]][NULL][envp NULL][strings...]`.
5. TSS `rsp0` is refreshed; `enter_ring3()` starts the program.
6. On exit/fault, `process_destroy()` and `vmm_destroy_address_space()` clean
   up, exit status is printed, and the shell prompt returns.

`programs/crt0.S` reads `argc`/`argv` from RSP and calls `main(argc, argv)`;
`main`'s return value becomes the exit code. `USER_SELFTEST` runs `/bin/hello`
automatically at boot.

---

## 15. Framebuffer, boot screen, and console

### 15.1 Framebuffer response

`kmain` requires at least one framebuffer. It copies the first
`struct limine_framebuffer` into kernel `.bss` (`fb_copy`) because the
bootloader's structure is not guaranteed to be mapped after the CR3 switch.
`address` is an HHDM virtual address; `width`, `height`, `pitch`, and `bpp`
describe the surface. The custom EFI loader fills the same structure from GOP.

### 15.2 Rendering

`fb_putpixel()` supports 32-bpp words, 24-bpp triplets, and 16-bpp RGB565;
rows start at `address + y * pitch`. `fb_getpixel()`, `fb_fill()`,
`fb_fill_rect()`, `fb_glyph()` (8x8 font with a deterministic glitch shear),
and `fb_title()` build the splash: black background, red wordmark, heavy rule,
barcode, corner brackets, and CRT scanlines. Scale is `width / 150`, minimum 3.

After ~36 PIT ticks, the screen is filled black and the console is initialized
over the usable area with a 2*scale margin.

### 15.3 Text console

`CON_SCALE = 2`, cell size 18x20 pixels. `console_putc()` handles `\n`, `\r`,
`\t`, wrapping, and pixel-wise scrolling; `console_write[_hex]`, `console_clear`,
and `console_backspace()` complete the API. Foreground red, background black.
Scrolling uses `fb_getpixel()`/`fb_putpixel()` so it works for all pixel
formats. `kputchar()` (declared in `console.h`) writes to both the console and
serial, and is used by the syscall dispatcher so programs' output is visible
in both places.

The shell shows a solid block cursor at the current write position. It is
enabled by `console_prompt()`, hidden by every write/scroll/clear/backspace so
it never paints over output, and toggled roughly twice a second from the main
loop using PIT ticks (`CURSOR_BLINK_TICKS = 9`). Typing restarts the blink
phase so the cursor stays solid while keys are being pressed.

### 15.4 Shell commands

`console_execute()` recognizes (case-insensitive):

| Command | Action |
| --- | --- |
| `HELP` | List commands and examples |
| `CLEAR` | Clear the console |
| `MEM` | Print PMM free-frame count |
| `TICKS` | Print PIT tick counter |
| `ECHO <text>` | Print the rest of the line |
| `HALT` | Disable interrupts and halt |
| `LS` | List initrd files (built-in) |
| `CAT <path>` | Print an initrd file (built-in, capped at 1 KiB) |
| `RUN <path> [args...]` | Run an ELF program from the initrd with arguments |

Unknown commands print an error. Editing is append/backspace only; arrow keys
are ignored. Paths passed to `CAT`/`RUN` are case-sensitive. Programs can also
list and read files themselves via syscalls 3-7 (`programs/c/ls.c`,
`programs/c/cat.c`).

### 15.5 Resource monitor program

`programs/c/monitor.c` is a user-space resource monitor. It uses only existing
syscalls - `sysinfo` (11) for the metrics, `getchar` (9) for input, and `write`
(2) for output - so the kernel and the program system are unchanged. Run it with
`RUN /BIN/MONITOR`.

The main loop polls `sys_getchar()` and re-reads `sys_sysinfo()`; a redraw
happens on the first iteration, whenever 9 PIT ticks (~0.5 s) have elapsed, or
immediately after **H** toggles the layout. There are two views:

- `VIEW_FULL`: uptime/ticks, PMM used/total/free frames plus a percentage,
  kernel heap used/free bytes, process pages mapped/limit, and the `kernel` and
  `cpu` strings from `sysinfo`.
- `VIEW_HUD`: the same figures condensed into three short lines.

Any key other than `H`/`h` exits the program and returns to the shell.

There are no clear-screen or cursor-positioning syscalls, so frames are
repainted in place. `FRAME_LINES` is 9 and `LINE_WIDTH` is 24 (fits a 640x480
console): every line is padded to the fixed width, and `move_to_frame_top()`
writes a `\b`/`\r` pair per row before a redraw. `console_backspace()` steps up
a row when already at column 0, and CR resets the column, so this anchors the
cursor at the previous frame's first row without scrolling. Both views always
emit nine lines, which keeps toggling stable. Because a user program owns the
console while it runs, the "HUD" is a compact view inside the program, not an
overlay over the shell.

---

## 16. Runtime call flow

### 16.1 Boot-time call graph

```text
Limine (BIOS)   or   efi_main (UEFI)
        `-- kmain
              |-- serial_init
              |-- base revision check
              |-- gdt_init -> gdt_load; TSS setup
              |-- keyboard_init
              |-- idt_init -> pic_remap, idt_load, lapic_disable, sti
              |-- dump_memmap
              |-- pmm_init -> frame test allocations
              |-- kmalloc_init
              |-- initrd_init (Limine module)
              |-- copy framebuffer struct into .bss
              |-- vmm_kernel_init -> cli, mov cr3, sti
              |-- syscall_init
              |-- vmm mapping test and dumps
              |-- PIT programming -> boot screen -> ~2 s wait
              |-- console_init -> status -> prompt
              |-- run_program("/bin/hello")   [USER_SELFTEST]
              `-- loop: keyboard_getchar / serial_poll / serial_getchar
                        -> console_input_char -> hlt
```

### 16.2 Interrupt-time flow

```text
CPU/PIC -> isrN -> isr_common -> isr_dispatch
              |-- vector 0-31: exception_halt
              |      |-- vector 14, ring 3: process_handle_page_fault
              |      |      |-- resolved: return to retry faulting instruction
              |      |      `-- unresolvable: fall through
              |      |-- ring 3: rewrite frame -> user_fault_return -> shell
              |      `-- ring 0: serial panic -> hlt
              |-- IRQ0: ticks++
              |-- IRQ1: keyboard_handle_scancode(inb(0x60))
              `-- EOI to PIC(s)
```

### 16.3 Syscall-time flow

```text
user program: syscall instruction
  -> syscall_entry (kernel stack, save regs)
  -> syscall_dispatch(num, a1, a2, a3, a4)
      |-- validate/copy user pointers (vmm_translate walk)
      `-- syscall.h cases (exit/putchar/write/open/read/close/list/
          stat/mprotect/getchar/save/sysinfo/brk/mmap/munmap)
  -> normal: sysretq back to user
  -> exit: restore kernel CR3/RSP, sti, ret to run_program caller
```

### 16.4 Program lifecycle

```text
shell RUN -> run_program
  -> initrd_find -> elf_present -> vmm_create_address_space -> process_init
  -> elf_load (PT_LOAD segments, page accounting)
  -> 16 stack pages + growable stack VMA (64-page max, guard page) -> argv image
  -> enter_ring3 -> user main()
  -> exit syscall or fault -> process_destroy -> vmm_destroy_address_space
  -> print status -> console_prompt
```

---

## 17. Debugging

### 17.1 Serial output

Primary debugging tool. Headless run:

```bash
qemu-system-x86_64 -machine q35 -m 256M -cdrom build/cortex.iso -boot d \
  -serial stdio -display none -no-reboot
```

Capture to a file with `-serial file:build/serial.log`. Commands can be typed
into the serial console (see `serial_poll`), e.g.:

```bash
(sleep 10; printf 'run /bin/ls\n'; sleep 12) | qemu-system-x86_64 ... -serial stdio
```

### 17.2 Symbols and address translation

`build/kernel.elf` has `-g` symbols:

```bash
readelf -h build/kernel.elf
objdump -d build/kernel.elf | less
nm -n build/kernel.elf | less
addr2line -e build/kernel.elf -f -C 0xffffffff80001234
```

Programs are separate ELFs at `build/programs/<name>`; use those with
`addr2line` for user RIPs.

### 17.3 GDB with QEMU

Start QEMU with `-s -S`, then:

```bash
gdb build/kernel.elf
```

```gdb
target remote :1234
break kmain
break run_program
break syscall_dispatch
break exception_halt
continue
info registers
x/16gx $rsp
x/32i $rip
bt
```

For UEFI debugging, use `make run-uefi` plus `-s -S`; the loader runs before
`kmain`, so breaking at `efi_main` requires loading `build/BOOTX64.EFI` as a
separate symbol file in GDB.

### 17.4 Inspecting build artifacts

```bash
xorriso -indev build/cortex.iso -find /
mdir -i build/esp.img ::
mdir -i build/esp.img ::/EFI/BOOT
tar -tvf initrd.tar
readelf -l build/programs/hello
objdump -h build/BOOTX64.EFI   # check PE sections, including .reloc
```

The ISO should contain `/boot/kernel`, `/boot/initrd.tar`, `/boot/esp.img`,
`/boot/limine/*`, `/EFI/BOOT/BOOTX64.EFI`, and root copies of `kernel.elf` and
`initrd.tar`.

---

## 18. Troubleshooting

### The build fails at the `ld` step

Check `linker.ld` and that all objects in `OBJS` were built; try `make clean;
make`. For the EFI app, verify `ld -V` lists the `i386pep` emulation.

### `mformat`/`mcopy` are missing

Install `mtools`. The ESP image cannot be built without it.

### `make run` cannot find QEMU

Install `qemu-system-x86_64` or ensure it is on `PATH`.

### `make run-uefi` fails to open OVMF

The Makefile expects `/usr/share/OVMF/OVMF_CODE_4M.fd` and
`OVMF_VARS_4M.fd`. Find your firmware with
`find /usr/share -iname 'OVMF*CODE*.fd'` and update `OVMF_DIR`.

### UEFI boots to the shell instead of our loader

Check the ISO's El Torito entry (`xorriso -indev build/cortex.iso
-report_el_torito as_mkisofs`) for `--efi-boot boot/esp.img`. The FAT image must
contain `EFI/BOOT/BOOTX64.EFI` plus `kernel.elf` and `initrd.tar` at its root.
OEM firmware may require a GPT ESP; the ISO uses `-efi-boot-part
--efi-boot-image` for that.

### The EFI loader prints `cannot open \kernel.elf`

UEFI paths use backslashes. The loader reads `\kernel.elf` and `\initrd.tar`
from its own volume. Check `mdir -i build/esp.img ::`.

### The EFI loader panics at `ExitBootServices`

A boot-services call was made after exiting, or the map key was stale. The
loader allocates the kernel stack before exiting and retries with a fresh map
key; if this still fails, check for allocations after the exit point.

### The kernel prints `unsupported Limine base revision`

Both boot paths must patch the base revision marker (word 2 = 0). Check that
the vendored Limine version and `limine.h` match for BIOS, and that the EFI
loader's request scanner found the marker.

### `INITRD: no module response` / no files

For BIOS, `limine.conf` must include `module_path: boot():/boot/initrd.tar`,
and the file must be in the ISO. For UEFI, the FAT image must contain
`initrd.tar`. Check `tar -tvf initrd.tar`.

### `PROG: no such file` or `not a valid ELF64 program`

Paths are case-sensitive and normalized without a leading slash. Check `LS`
from the shell. Programs must be ET_EXEC/ET_DYN x86-64 ELF64 files; build them
with the project Makefile so `programs/linker.ld` is used.

### `USER PROCESS KILLED` or `PROG: killed by fault`

A ring-3 fault was isolated and the process was killed. The serial log shows
the exception, RIP, CR2, and cause. Use `addr2line -e build/programs/<name>` on
the user RIP.

### `USER: write unmapped page` / `-1` from a syscall

The syscall layer rejected a user pointer: it was outside user space or its
page was not present/user-accessible. Ensure the buffer is on the program's
stack or in a mapped ELF segment.

### `PMM: no space for bitmap!`

No usable region >= 1 MiB was large enough. Try a larger `-m` value such as
`-m 256M`.

### `warning: no timer IRQ observed`

Check IDT/PIC setup, IRQ0 mask (`0xFC`), `sti`, PIT programming, and local APIC
disable.

### The screen is blank but serial works

The framebuffer request may have failed or the mode may be unsupported. Check
the serial log for `no framebuffer available`; try the other boot path.

---

## 19. Coding conventions

- C files use 2-space indentation.
- Headers use include guards; public functions are declared in matching `.h`.
- Internal helpers are `static`.
- Inline port I/O helpers live in `kernel/io.h`.
- Assembly entry points are `.global` and typed with `.type`.
- Hardware constants are `#define`s near the top of their file.
- Error paths print a serial message and halt or return.
- User programs avoid libc and use `programs/lib/sys.h`.
- UEFI code uses `EFIAPI` (`__attribute__((ms_abi))`) for every protocol call.

The codebase intentionally avoids libc dependencies, C++/runtime features,
complex build systems, and generated code.

### Adding a new kernel C file

1. Add `kernel/foo.c` and `kernel/foo.h`.
2. Add `$(BUILD)/foo.o` to `OBJS` in the `Makefile`.
3. Include the header from `kernel/main.c` or another subsystem.
4. Rebuild with `make`.

### Adding a new user program

1. Add `programs/c/foo.c` (C) or `programs/asm/foo.S` (assembly) with
   `int main(int argc, char **argv)`.
2. Use `programs/lib/sys.h` for syscalls (C only; asm uses raw syscalls).
3. Run `make`; the program is built and added to `initrd.tar` as `bin/foo`.
4. Boot and type `run /bin/foo`.

### Adding a syscall

1. Add a `#define SYSCALL_*` in `kernel/syscall.h`.
2. Add a `case` to `syscall_dispatch()` in `kernel/syscall.c`, validating user
   pointers with the helpers there.
3. Add an inline wrapper in `programs/lib/sys.h`.

---

## 20. Current limitations

### Memory

- Mapping supports 4 KiB leaves plus 2 MiB / 1 GiB huge-page mappings with
  splitting; the 1 GiB path is implemented but requires a 1 GiB aligned
  contiguous physical range (the 256 MiB QEMU test image only exercises the
  2 MiB path).
- User pages are demand-allocated from RAM only: no swap, file-backed
  mappings, or overcommit accounting beyond the per-process page limit.
- Copy-on-write primitives exist and are tested, but there is no `fork()` or
  multi-process scheduler yet to make COW user-visible.
- The heap coalesces and returns whole free pages and has `krealloc`, but is
  not thread-safe; the slab allocator only caches objects up to 2048 bytes.
- The PMM does not zero frames or lock the bitmap; it tracks refcounts and
  contiguous/aligned allocations.
- The user stack starts at 16 mapped pages and can grow down to 64 pages; a
  guard page below the limit triggers a fault.

### Execution

- One user program at a time; no scheduler, multitasking, threads, or TLS.
- No FPU/SSE context management or stack canaries.
- User programs have no environment block (envp is a single NULL) and no
  dynamic linker - they must be statically linked and freestanding.
- No file creation or persistence: `save` overwrites an existing initrd file
  in RAM only, and nothing is written to disk.

### Devices and I/O

- PS/2 scancode set 1 only; extended keys are ignored.
- No cellFS yet - the planned custom simple filesystem - and no persistent storage.
- No ACPI, APIC/IOAPIC, SMP, or networking.
- No RTC or wall-clock time.

### Presentation

- One foreground/background colour pair; no text attributes (the cursor is a
  solid foreground block, not a styled glyph).
- Append/backspace-only command line; the cursor marks the end of the line, so
  there is no history or in-line cursor movement.
- Only the first framebuffer is used; no palette/indexed modes.
- Pixel-wise scrolling is not optimized for high-frequency output.

### Testing

- No unit tests, automated boot tests, or CI.
- Testing is manual through QEMU and serial output.

---

## 21. Roadmap

Near-term:

- [x] PMM allocation/free and a boot-time exercise
- [x] Framebuffer console, boot screen, keyboard queue, and shell
- [x] Kernel heap
- [x] ELF64 program loader and per-process address spaces
- [x] User mode, syscalls, and initrd file access
- [x] Custom UEFI bootloader
- [x] Protection-change operations (`vmm_protect` / `mprotect`)
- [x] Memory statistics via `sysinfo` (total/free 4 KiB frames, PIT ticks)
- [x] In-place initrd writes via `save` (RAM-backed, one 512-byte tar block)
- [x] Empty-page-table reclamation
- [x] PMM statistics/assertions and bounds checks in bitmap helpers
- [x] Heap coalescing and returning whole free pages to the PMM
- [x] `realloc` for the kernel heap (`krealloc`)
- [x] Kernel heap statistics via `sysinfo` (used/free bytes)
- [x] Dirty/accessed-bit handling
- [ ] Arrow-key line editing and command history
- [ ] Panic/assertion helpers with addr2line-friendly stack traces

Mid-term:

- [x] 4-level paging and address spaces
- [x] Huge pages with splitting, guard pages, and user stack growth
- [x] A virtual-memory allocator for user programs (`mmap`/`brk`)
- [x] Per-process memory accounting and limits
- [x] Demand paging with a page-fault handler
- [x] Copy-on-write pages (kernel primitive ready; user COW awaits fork)
- [x] Slab allocator / fixed-size caches for kernel objects
- [ ] Preemptive scheduler, kernel threads, and multiple processes with PIDs
- [ ] Synchronization primitives (spinlocks, semaphores)
- [ ] Signals, `fork`/`exec`, and environment blocks
- [ ] cellFS: allocation bitmap of 4096-byte cells; file table entries with
      length-in-cells and exact byte size
- [ ] cellFS file creation, writes, and `creat`/`seek` syscalls
- [ ] Single-cell v1 folders with 16-byte names
- [ ] Optional later: back cellFS with a simple disk driver (no generic VFS)
- [ ] Exploratory: HolyC-style "core document" format
- [ ] ACPI table parsing and APIC/IOAPIC support

Long-term:

- [ ] SMP support
- [ ] USB (xHCI) keyboard and storage
- [ ] Networking
- [ ] Graphics improvements (fonts, double buffering)
- [ ] RTC/wall-clock time
- [ ] Shell pipelines, redirection, and user programs replacing builtins
- [ ] Automated CI boot tests and real-hardware testing
- [ ] Unit tests and syscall fuzzing

---

## 22. License

CORTEX_OS is released under the MIT License. See [LICENSE](LICENSE).

```text
SPDX-License-Identifier: MIT
```

The vendored Limine files are covered by their own upstream license, included
at `limine/LICENSE`.

---

## Appendix A: I/O ports

| Port | Device | Use |
| --- | --- | --- |
| `0x3F8`-`0x3FF` | COM1 | Serial data and control |
| `0x20` / `0x21` | PIC master | Command / data |
| `0xA0` / `0xA1` | PIC slave | Command / data |
| `0x40`-`0x43` | 8254 PIT | Channel 0 and command |
| `0x60` | Keyboard controller | Scancode data port |
| `0x80` | Unused I/O port | Short I/O delay (`io_wait`) |
| `0xC0000080`-`0xC0000084` | MSRs | EFER, STAR, LSTAR, SFMASK (accessed with `rdmsr`/`wrmsr`, not I/O ports) |

---

## Appendix B: Interrupt vectors

| Vector | Source | Handler |
| --- | --- | --- |
| 0 | Divide error | `exception_halt` |
| 1 | Debug | `exception_halt` |
| 2 | NMI | `exception_halt` (IST) |
| 3 | Breakpoint | `exception_halt` |
| 4 | Overflow | `exception_halt` |
| 5 | Bound range | `exception_halt` |
| 6 | Invalid opcode | `exception_halt` |
| 7 | Device not available | `exception_halt` |
| 8 | Double fault | `exception_halt` (IST1) |
| 9 | Coprocessor overrun | `exception_halt` |
| 10 | Invalid TSS | `exception_halt` |
| 11 | Segment not present | `exception_halt` |
| 12 | Stack-segment fault | `exception_halt` |
| 13 | General protection fault | `exception_halt` |
| 14 | Page fault | `exception_halt` (prints CR2 and cause) |
| 15 | Reserved | `exception_halt` |
| 16 | x87 FP exception | `exception_halt` |
| 17 | Alignment check | `exception_halt` |
| 18 | Machine check | `exception_halt` (IST) |
| 19 | SIMD FP exception | `exception_halt` |
| 20 | Virtualization exception | `exception_halt` |
| 21 | Control protection | `exception_halt` |
| 22-28 | Reserved | `exception_halt` |
| 29 | VMM communication | `exception_halt` |
| 30 | Security exception | `exception_halt` |
| 31 | Reserved | `exception_halt` |
| 32 | IRQ0 | PIT tick (`ticks++`) |
| 33 | IRQ1 | Keyboard scancode decoding |
| 34-39 | IRQ2-IRQ7 | Acknowledged, no device handler |
| 40-47 | IRQ8-IRQ15 | Acknowledged, no device handler |

Ring-3 exceptions vector 0-31 kill the user process via `user_fault_return`;
kernel exceptions halt the system. Only IRQ0 and IRQ1 are unmasked.

---

## Appendix C: Example boot log

Representative BIOS boot log. Addresses, region sizes, and frame counts vary
with the bootloader, firmware, and QEMU memory size. UEFI does not print the
`kernel entered via Limine` line; it prints the custom loader banner first.

```text
CORTEX_OS: kernel entered via Limine
CORTEX_OS: GDT loaded
TSS rsp0: 0xFFFFFFFF80012440
TSS ist1: 0xFFFFFFFF8000D260
CORTEX_OS: keyboard input ready
CORTEX_OS: IDT loaded (IRQ0 timer, IRQ1 keyboard)
HHDM offset: 0xFFFF800000000000
0x0000000000001000 len 0x000000000005F000 BOOTLOADER_RECLAIMABLE
0x0000000000060000 len 0x000000000003F000 USABLE
...
0x00000000FD000000 len 0x00000000003E8000 FRAMEBUFFER
PMM top adress: 0x000000000FF6E000
PMM frames: 0x000000000000FF6E
PMM bitmap bytes: 0x0000000000001FEE
PMM bitmap phys: 0x0000000000100000
PMM bitmap virt: 0xFFFF800000100000
PMM free frames: 0x000000000000FE61
PMM test a: 0x0000000000060000
PMM test b: 0x0000000000061000
PMM text c: 0x0000000000062000
PMM test d: 0x0000000000061000
PMM free now: 0x000000000000FE5E
KMALLOC: heap ready (hhdm 0xFFFF800000000000)
INITRD: files: 0x0000000000000005
INITRD: module loaded, 0x0000000000000001 module(s)
switched to kernel PML4
SYSCALL: EFER after: 0x0000000000000B01 (SCE=1)
CORTEX_OS: boot screen ready
CORTEX_OS: timer IRQ active
CORTEX_OS: framebuffer console ready
CORTEX_OS: running user selftest via initrd ELF loader
PROG: entering ring 3 at RIP 0x0000000000400000 argc 0x0000000000000001
Hello from a cortex_os userspace program!
This ELF was loaded from the initrd by the kernel.
1 + 2 = 3
argc = 1
argv[0] = /bin/hello
USER: exit syscall (code 0x0000000000000000)
PROG: PMM frames free before/after: 0x.../0x...
PROG: exited with code 0x0000000000000000
```

The last lines confirm the kernel reached its own page tables, parsed the
initrd, and ran a ring-3 ELF program that exited cleanly.
