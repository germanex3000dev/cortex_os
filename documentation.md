# CORTEX_OS — Technical Documentation

This document describes the design and implementation of CORTEX_OS as it
currently exists. It is intended for someone reading the source for the first
time, modifying the kernel, or using it as a starting point for their own
x86-64 kernel.

CORTEX_OS is a small, freestanding x86-64 kernel. It boots through Limine,
runs in the higher half of virtual memory, installs its own descriptor tables,
handles CPU exceptions and legacy PIC interrupts, reports diagnostics over a
serial port, initializes a bitmap physical memory manager, shows a boot screen
on the framebuffer, and then switches to a full-screen framebuffer text
console.

The project is deliberately small. Most files are a few dozen lines, and there
are no hidden frameworks or runtime libraries.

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
10. [Framebuffer, boot screen, and console](#10-framebuffer-boot-screen-and-console)
11. [Runtime call flow](#11-runtime-call-flow)
12. [Debugging](#12-debugging)
13. [Troubleshooting](#13-troubleshooting)
14. [Coding conventions](#14-coding-conventions)
15. [Current limitations](#15-current-limitations)
16. [Roadmap](#16-roadmap)
17. [License](#17-license)
18. [Appendix A — I/O ports](#appendix-a-io-ports)
19. [Appendix B — Interrupt vectors](#appendix-b-interrupt-vectors)
20. [Appendix C — Example boot log](#appendix-c-example-boot-log)

---

## 1. Overview

### 1.1 What CORTEX_OS is

CORTEX_OS is an educational operating-system kernel with the following
properties:

- **Architecture:** x86-64, long mode.
- **Boot protocol:** Limine protocol, base revision 5.
- **Kernel model:** higher-half, monolithic kernel.
- **Language:** freestanding C11 (`gnu11`) plus x86-64 assembly.
- **Build output:** an ELF64 kernel and a hybrid BIOS/UEFI ISO.
- **Runtime dependencies:** none; no libc, no external allocator, no runtime
  library.
- **Primary diagnostics:** COM1 serial output.
- **Visual output:** a boot screen followed by a framebuffer text console.

The kernel does not currently run user programs. It boots, initializes core
subsystems, shows the boot screen for about two seconds, switches to the
console, reports what it found, and then waits in a `hlt` loop. Timer
interrupts continue to fire, and IRQ1 feeds keyboard scancodes into a queue
that drives the interactive console.

### 1.2 Current status

Implemented:

- Limine requests and boot handoff
- Higher-half linker layout
- Serial diagnostics
- GDT with kernel and user descriptors
- IDT with exception and IRQ stubs
- 8259 PIC remapping
- PIT timer interrupt
- PS/2 keyboard scancode decoding and IRQ-fed input queue
- Exception panic reporting
- Limine memory-map parsing
- Bitmap PMM initialization, frame allocation, freeing, and accounting
- Basic 4-level page-table mapping and unmapping with `vmm_map()` /
  `vmm_unmap()`
- Framebuffer rendering with 16/24/32-bpp support
- Boot screen with a two-second delay
- Full-screen framebuffer text console with wrapping and scrolling
- Interactive console input with line editing and basic commands
- BIOS and UEFI ISO generation
- QEMU run targets

Not implemented:

- Kernel heap
- Full virtual memory manager: empty-table reclamation, huge-page splitting,
  and per-process address spaces
- User mode and syscalls
- Scheduler and multitasking
- Filesystem and disk drivers
- ACPI, APIC, SMP, and multicore support
- Networking
- Arrow-key line editing and command history
- Automated tests

### 1.3 Design constraints

The code favors clarity over abstraction. In particular:

- There is no hardware abstraction layer.
- There is no generic driver model.
- There is no dynamic memory allocation in the kernel yet.
- Data structures are fixed-size static arrays where possible.
- All kernel code assumes a single CPU.
- The build targets x86-64 Linux hosts using the host `gcc` and `ld`.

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
- Limine binaries from the repository's `limine/` directory

For emulation:

- `qemu-system-x86_64`
- OVMF firmware files for the UEFI target

For debugging:

- `gdb`
- binutils (`objdump`, `readelf`, `nm`)

No cross-compiler is required because the host is already x86-64. The compiler
is invoked with `-ffreestanding`, so it does not link against the host libc.

### 2.2 Installing packages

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

The `run-uefi` target uses this firmware path:

```text
/usr/share/OVMF/OVMF_CODE_4M.fd
```

If your distribution stores OVMF elsewhere, update the `OVMF` variable in the
`Makefile`.

### 2.3 Repository-provided Limine files

The following files are vendored:

```text
limine/limine                 # limine host utility
limine/limine-bios.sys        # BIOS stage 2
limine/limine-bios-cd.bin     # BIOS CD boot record
limine/limine-uefi-cd.bin     # UEFI CD boot image
limine/BOOTX64.EFI            # x86-64 UEFI loader
```

The build does not require a system-wide Limine installation. The vendored
Limine source and binaries retain their upstream license, included at
`limine/LICENSE`.

---

## 3. Repository layout

```text
cortex_os/
├── Makefile                 # compile, link, ISO, and QEMU targets
├── linker.ld                # higher-half ELF layout
├── limine.conf              # Limine boot menu entry
├── README.md                # project overview and quick start
├── documentation.md         # this document
├── LICENSE                  # MIT license
├── kernel/
│   ├── main.c               # kmain, Limine requests, framebuffer, console
│   ├── serial.c             # COM1 driver
│   ├── serial.h
│   ├── io.h                 # inline port I/O helpers
│   ├── gdt.c                # GDT construction and loading
│   ├── gdt.h
│   ├── idt.c                # IDT, PIC, PIT tick counter, exception handling
│   ├── idt.h
│   ├── keyboard.c           # PS/2 scancode decoding and input queue
│   ├── keyboard.h
│   ├── interrupts.S         # descriptor loaders and interrupt entry stubs
│   ├── pmm.c                # bitmap physical memory manager
│   ├── pmm.h
│   ├── vmm.c                # 4-level page-table walking and mapping
│   ├── vmm.h
│   ├── limine.h             # vendored Limine protocol definitions
│   └── font8x8.h            # public-domain 8x8 bitmap font
├── limine/                  # vendored Limine source and binaries
├── old/                     # original 16-bit real-mode experiments
├── build/                   # generated build output, git-ignored
└── .gitignore               # ignores build/ and *.o
```

The `old/` directory is not compiled. It preserves the earlier BIOS boot-sector
experiments (`boot.asm`, `print.asm`, `load.asm`, and related files) that
predate the move to Limine and long mode.

---

## 4. Build system

### 4.1 Make targets

| Target | Description |
| --- | --- |
| `make` / `make all` | Build `build/cortex.iso` |
| `make clean` | Remove the entire `build/` directory |
| `make run` | Boot the ISO in QEMU with BIOS firmware |
| `make run-uefi` | Boot the ISO in QEMU with OVMF |

### 4.2 Compiler and linker flags

The kernel is compiled with:

```make
CFLAGS := -std=gnu11 -O2 -g \
          -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
          -mno-red-zone -mcmodel=kernel -mgeneral-regs-only \
          -Wall -Wextra -Ikernel
```

Why each flag matters:

| Flag | Purpose |
| --- | --- |
| `-std=gnu11` | C11 with GNU extensions |
| `-O2` | Optimization |
| `-g` | Debug symbols in `kernel.elf` |
| `-ffreestanding` | Do not assume a hosted C environment |
| `-fno-stack-protector` | No stack-canary runtime is available |
| `-fno-pic`, `-fno-pie` | Kernel is linked at a fixed higher-half address |
| `-mno-red-zone` | Interrupts may use the stack below `rsp`; the red zone must not |
| `-mcmodel=kernel` | Use the kernel code model for addresses above 2 GiB |
| `-mgeneral-regs-only` | Do not emit SSE/AVX state usage before FPU setup |
| `-Wall -Wextra` | Enable warnings |
| `-Ikernel` | Resolve kernel headers |

Linking uses:

```make
LDFLAGS := -nostdlib -static -T linker.ld -z max-page-size=0x1000
```

- `-nostdlib` — do not link libc or startup files.
- `-static` — no dynamic linking.
- `-T linker.ld` — use the project linker script.
- `-z max-page-size=0x1000` — align ELF segments to 4 KiB.

### 4.3 Object files

The `OBJS` list is explicit:

```make
OBJS := $(BUILD)/main.o $(BUILD)/serial.o $(BUILD)/gdt.o \
        $(BUILD)/idt.o $(BUILD)/interrupts.o $(BUILD)/pmm.o \
        $(BUILD)/keyboard.o $(BUILD)/vmm.o
```

Adding a new `.c` or `.S` file requires adding its object to this list unless
the Makefile is changed to discover sources automatically.

The C pattern rule depends on all `kernel/*.h` files, so editing a header
causes all C objects to rebuild:

```make
$(BUILD)/%.o: kernel/%.c $(wildcard kernel/*.h) | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@
```

### 4.4 ISO construction

The ISO target performs these steps:

1. Create `build/iso/boot/limine/` and `build/iso/EFI/BOOT/`.
2. Copy `build/kernel.elf` to `build/iso/boot/kernel`.
3. Copy `limine.conf` to `build/iso/boot/limine/limine.conf`.
4. Copy the Limine BIOS and UEFI boot files into the image tree.
5. Copy `BOOTX64.EFI` into the EFI boot path.
6. Use `xorriso` to create a hybrid ISO with both BIOS and UEFI boot records.
7. Run `limine bios-install` to install the BIOS boot stages into the image.

The result is `build/cortex.iso`, which can boot on BIOS or UEFI systems and in
QEMU.

### 4.5 Build outputs

| File | Purpose |
| --- | --- |
| `build/kernel.elf` | Linked kernel with symbols |
| `build/*.o` | Individual object files |
| `build/cortex.iso` | Bootable hybrid ISO |
| `build/iso/` | Staging tree used to build the ISO |

`build/` is ignored by git.

### 4.6 Clean rebuild

```bash
make clean
make
```

Because the Makefile uses explicit object lists and header wildcards, a clean
build is the simplest way to rule out stale objects after changing build flags.

---

## 5. Boot process

### 5.1 Limine and the ISO

`limine.conf` contains a single boot entry:

```text
/CORTEX_OS
    protocol: limine
    path: boot():/boot/kernel
```

Limine loads `build/kernel.elf` from the ISO, reads the kernel's Limine request
structures, prepares the boot environment, and transfers control to the ELF
entry point.

### 5.2 Linker layout

`linker.ld` defines an ELF64 x86-64 image with four loadable program headers:

```ld
PHDRS {
  requests PT_LOAD;
  text     PT_LOAD;
  rodata   PT_LOAD;
  data     PT_LOAD;
}
```

The kernel starts at:

```ld
. = 0xffffffff80000000;
```

Sections are placed in this order:

| Section | Contents |
| --- | --- |
| `.limine_requests` | Limine request structures and start/end markers |
| `.text` | Executable code |
| `.rodata` | Read-only data, including the font and stubs table |
| `.data` | Initialized writable data |
| `.bss` | Zero-initialized writable data |

Each major section is page-aligned. The linker script discards `.eh_frame` and
note sections, which are not needed by a freestanding kernel.

The Limine request section is kept intact because Limine scans the loaded image
for the request markers. It is placed first so the requests are easy to locate
in the ELF.

### 5.3 Limine requests

`kernel/main.c` defines the request structures with explicit sections and
`used` attributes:

```c
__attribute__((used, section(".limine_requests_start_marker")))
static volatile uint64_t limine_requests_start_marker[] =
    LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile uint64_t limine_base_revision[] =
    LIMINE_BASE_REVISION(5);
```

The kernel requests:

| Request | Purpose |
| --- | --- |
| Base revision | Verifies that Limine supports the expected protocol revision |
| Framebuffer | Obtains the framebuffer address, dimensions, pitch, and bpp |
| Memory map | Obtains physical memory regions and their types |
| HHDM | Obtains the higher-half direct map offset |

`LIMINE_BASE_REVISION_SUPPORTED()` checks whether Limine accepted revision 5.
If not, the kernel prints an error and halts.

The requests are marked `volatile` because Limine writes the responses into
the structures during boot.

### 5.4 `kmain` boot sequence

`kmain()` is the kernel entry point. The current sequence is:

1. Initialize COM1 serial output.
2. Print the entry message.
3. Verify the Limine base revision.
4. Load the GDT.
5. Initialize the keyboard input queue.
6. Initialize the IDT, remap the PIC, disable the local APIC, and enable
   interrupts.
7. Dump the Limine memory map over serial.
8. Initialize the PMM if both the memory map and HHDM responses exist.
9. Exercise the PMM with a few allocations, a free, and a reuse allocation.
10. Initialize the VMM with the HHDM offset and walk a few mappings.
11. Program PIT channel 0 for ~18.2 Hz.
12. Validate the framebuffer response.
13. Draw the boot screen.
14. Wait for 36 PIT ticks (just under two seconds), with a bounded busy-wait
    fallback if timer interrupts are broken.
15. Clear the screen and initialize the full-screen text console.
16. Print boot status and the command prompt.
17. Drain queued keyboard characters and handle commands in a `hlt` loop.

The order matters:

- Serial comes first so every later stage can report progress.
- The GDT is loaded before the IDT because IDT gates use the kernel code
  selector `0x08`.
- The keyboard queue is initialized before interrupts are enabled, so an
  early IRQ1 cannot write into an uninitialized queue.
- The IDT and PIC are initialized before enabling interrupts.
- The memory map is dumped before PMM initialization so the raw regions are
  visible even if PMM setup fails.
- The PMM uses the HHDM offset to access physical memory, so both responses
  must be present.
- The framebuffer is initialized last because it is not needed for early
  diagnostics.

### 5.5 Why higher half?

The kernel is linked at `0xffffffff80000000`, in the top canonical half of the
64-bit address space. This is the conventional location for a 64-bit kernel:

- It leaves the lower half available for user processes later.
- It matches the `-mcmodel=kernel` code model.
- Limine supports loading higher-half kernels directly.
- The HHDM gives the kernel a linear mapping of physical memory without
  identity-mapping low addresses into user space.

The kernel starts with the page tables Limine created. `vmm_map()` can add
4 KiB mappings by allocating lower-level tables from the PMM and walking the
existing PML4; `vmm_unmap()` removes them without allocating. It does not build
a separate address space yet. The kernel relies on the mappings Limine
establishes.

---

## 6. Serial console

### 6.1 Hardware

The serial driver uses COM1 at the standard I/O base `0x3F8`.

Initialization sequence:

| Port | Value | Meaning |
| --- | --- | --- |
| `0x3F9` | `0x00` | Disable UART interrupts |
| `0x3FB` | `0x80` | Enable divisor latch access (DLAB) |
| `0x3F8` | `0x03` | Divisor low byte |
| `0x3F9` | `0x00` | Divisor high byte |
| `0x3FB` | `0x03` | 8 data bits, no parity, 1 stop bit |
| `0x3FA` | `0xC7` | Enable and clear FIFOs |
| `0x3FC` | `0x03` | RTS/DSR |

The divisor of 3 with the default 115200 Hz clock gives 38400 baud. The QEMU
command uses `-serial stdio`, so output appears on the terminal.

### 6.2 API

```c
void serial_init(void);
void serial_putc(char c);
void serial_write(const char *s);
void serial_write_hex(uint64_t value);
```

- `serial_init()` configures COM1.
- `serial_putc()` waits for the transmit holding register to become empty and
  writes one byte.
- `serial_write()` writes a NUL-terminated string and converts `\n` to `\r\n`.
- `serial_write_hex()` prints a `0x` prefix followed by exactly 16 uppercase
  hexadecimal digits.

The fixed-width hex format makes addresses and memory sizes align nicely in the
boot log.

### 6.3 Limitations

The serial driver is polled. It does not use interrupts, has no receive path,
and does not implement flow control. It is a diagnostic output, not a general
serial subsystem.

---

## 7. Global Descriptor Table

### 7.1 Purpose

Even in 64-bit mode, the CPU requires a valid GDT. Most segment bases and
limits are ignored in long mode, but code and data selectors still describe
privilege level and access rights.

`kernel/gdt.c` builds five descriptors:

| Index | Selector | Descriptor | Privilege |
| --- | --- | --- | --- |
| 0 | `0x00` | Null | — |
| 1 | `0x08` | Kernel code | Ring 0 |
| 2 | `0x10` | Kernel data | Ring 0 |
| 3 | `0x1B` | User code | Ring 3 |
| 4 | `0x23` | User data | Ring 3 |

The user selectors include RPL 3 in their low two bits (`0x18 | 3 = 0x1B`,
`0x20 | 3 = 0x23`).

### 7.2 Descriptor fields

Each 8-byte descriptor contains:

- 16-bit limit low
- 16-bit base low
- 8-bit base middle
- 8-bit access byte
- 8-bit granularity/limit high
- 8-bit base high

The code uses:

- `GDT_ACCESS_PRESENT` (`0x80`) for present descriptors
- `GDT_ACCESS_DPL0` / `GDT_ACCESS_DPL3` for privilege
- `GDT_ACCESS_CODE` / `GDT_ACCESS_DATA` for code/data type
- `GDT_ACCESS_EXEC` and `GDT_ACCESS_RW`
- `GDT_GRAN_4K` for 4 KiB granularity
- `GDT_GRAN_LONG` for 64-bit code

The kernel and user code/data descriptors use a limit of `0xFFFFF` with 4 KiB
granularity, giving a 4 GiB range. In long mode the base fields are effectively
ignored for code and data, and the kernel uses a flat address space.

### 7.3 Loading the GDT

`gdt_init()` fills the array, sets the GDTR limit and base, and calls
`gdt_load()`:

```asm
gdt_load:
    lgdt (%rdi)

    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss

    pushq $0x08
    leaq .Lgdt_flush(%rip), %rax
    pushq %rax
    lretq
```

The far return reloads `CS` with selector `0x08`. The data segment registers
are reloaded with `0x10`. `%ss` is also set to the kernel data selector.

The user descriptors are prepared for future ring-3 support, but the kernel
does not return to user mode yet.

---

## 8. Interrupts and exceptions

### 8.1 IDT layout

`kernel/idt.c` defines a 256-entry IDT. Each entry is 16 bytes:

| Field | Size | Meaning |
| --- | --- | --- |
| `offset_low` | 16 bits | Handler address bits 0–15 |
| `selector` | 16 bits | Code selector (`0x08`) |
| `ist` | 8 bits | Interrupt stack table index |
| `flags` | 8 bits | Present, DPL, and gate type |
| `offset_middle` | 16 bits | Handler address bits 16–31 |
| `offset_high` | 32 bits | Handler address bits 32–63 |
| `zero` | 32 bits | Reserved |

All populated entries currently use:

- selector `0x08`
- IST index `0`
- flags `0x8E` (present, DPL 0, 64-bit interrupt gate)

Entries `0–31` are CPU exceptions. Entries `32–47` are the remapped legacy
hardware IRQs. The remaining entries are left zeroed.

### 8.2 Assembly stubs

`kernel/interrupts.S` defines one stub per vector using two macros:

- `ISR_NOERR num` pushes a dummy error code and the vector number.
- `ISR_ERR num` pushes only the vector number, because the CPU already pushed
  an error code.

All stubs jump to `isr_common`, which:

1. Pushes general-purpose registers `rax`, `rbx`, `rcx`, `rdx`, `rsi`, `rdi`,
   `rbp`, and `r8`–`r15`.
2. Passes the current stack pointer as the first argument to `isr_dispatch`.
3. Aligns the stack to 16 bytes before the C call.
4. Calls `isr_dispatch`.
5. Restores the stack pointer and registers.
6. Discards the vector and error-code slots.
7. Executes `iretq`.

The `interrupt_frame` structure in `idt.h` mirrors the resulting stack layout:

```text
r15 ... rax        pushed by isr_common
vector             pushed by the stub
error              pushed by stub or CPU
rip, cs, rflags    pushed by the CPU
rsp, ss            pushed by the CPU on privilege change
```

Because all current interrupts come from ring 0, the CPU does not push `rsp`
and `ss` for ordinary interrupts. The structure still defines them so it can
represent a future privilege-change frame.

### 8.3 PIC remapping

The 8259 PIC is remapped away from the CPU exception vectors:

| PIC | Vector range |
| --- | --- |
| Master | 32–39 |
| Slave | 40–47 |

The initialization sequence sends ICW1–ICW4 to both PICs and configures the
slave on IRQ2 of the master.

The final masks are:

```c
outb(PIC1_DATA, 0xFC); /* IRQ0 and IRQ1 enabled */
outb(PIC2_DATA, 0xFF); /* all slave IRQs masked */
```

So only the timer and keyboard IRQs reach the CPU. Every other IRQ is masked.

The EOI sequence is:

- If the vector is from the slave (`>= 40`), send EOI to the slave PIC.
- Always send EOI to the master PIC.

### 8.4 Local APIC

Limine enables the local APIC. On some systems this leaves the legacy PIC's
`ExtINT` delivery path disabled through LVT0, so the kernel disables the local
APIC before relying on the 8259:

1. Read `IA32_APIC_BASE` (MSR `0x1B`).
2. Clear bit 11 (the global APIC enable bit).
3. Write the value back.

This makes the legacy PIC drive the CPU interrupt pin directly. It is a
temporary arrangement until an APIC/IOAPIC driver exists.

### 8.5 PIT timer

After IDT initialization, `kmain` programs PIT channel 0:

```c
outb(0x43, 0x36);
outb(0x40, 0x00);
outb(0x40, 0x00);
```

The command byte `0x36` selects:

- channel 0
- lobyte/hibyte access
- mode 3 (square wave)
- binary counting

A divisor of `0` means `65536`, producing:

```text
1,193,182 Hz / 65,536 ≈ 18.2065 Hz
```

The IRQ0 handler increments a `volatile uint64_t ticks` counter. The kernel
exposes it through `timer_ticks()`.

After drawing the boot screen, `kmain` waits for 36 timer ticks, which is just
under two seconds at 18.2 Hz. If the tick count changes, it prints:

```text
CORTEX_OS: timer IRQ active
```

Otherwise it prints a warning and continues after a bounded busy-wait. This is
both the boot-screen delay and a sanity check for the entire
PIC → IDT → stub → C handler path.

### 8.6 Keyboard IRQ

IRQ1 is unmasked. The handler reads the scancode from port `0x60` and passes
it to the keyboard driver:

```c
} else if (vector == 33) {
    keyboard_handle_scancode(inb(0x60));
}
```

`kernel/keyboard.c` decodes PS/2 scancode set 1. It:

- separates make codes from break codes using bit 7;
- tracks the left and right shift keys and toggles caps lock;
- translates letters, digits, punctuation, space, backspace, tab, and enter;
- ignores extended `0xE0` keys such as arrows, function keys, and keypad
  enter.

Decoded characters go into a 128-byte ring buffer. IRQ1 only enqueues a
character; it never touches the framebuffer. The main loop later drains the
queue with `keyboard_getchar()` and performs all drawing in normal context.
If the queue fills, additional keys are dropped rather than overwriting unread
input.

### 8.7 Exceptions

`isr_dispatch()` treats vectors below 32 as CPU exceptions. The handler:

1. Disables interrupts.
2. Looks up a human-readable exception name.
3. Prints the name, vector, RIP, and error code over serial.
4. Halts the CPU forever.

Example output:

```text
*** CPU EXCEPTION: Page fault (vector 0x000000000000000E) ***
RIP: 0xFFFFFFFF80001234
Error code: 0x0000000000000002
Kernel halted.
```

The error code is always printed, including for exceptions that do not push
one, because the no-error stubs push a dummy zero.

This is a panic path, not a recoverable exception mechanism. There is no
page-fault handler, no signal delivery, and no kernel debugger.

---

## 9. Physical memory manager

### 9.1 Responsibilities

The physical memory manager (PMM) tracks which 4 KiB physical frames are
available. It is the foundation for a future page allocator, heap, and virtual
memory manager.

The current implementation only initializes the frame bitmap and reports how
many frames are free. It does not yet allocate or free frames at runtime.

### 9.2 Bitmap model

One bit represents one 4 KiB frame:

| Bit value | Meaning |
| --- | --- |
| `0` | Free |
| `1` | Used, reserved, or unavailable |

Frame `N` lives in:

```text
byte index: N / 8
bit index:  N % 8
```

A frame's physical address is:

```text
frame * 4096
```

The bitmap is stored in physical RAM and accessed through the Limine HHDM:

```c
bitmap = (uint8_t *)(bitmap_phys + hhdm_offset);
```

The bitmap itself occupies physical pages, so those pages are reserved in the
bitmap after the usable regions are marked free.

### 9.3 Static state

`kernel/pmm.c` keeps this state:

```c
static uint64_t top_adress;   /* Highest usable byte + 1 */
static uint64_t frame_count;  /* Number of 4 KiB frames */
static uint64_t bitmap_bytes; /* Bytes needed for the bitmap */
static uint8_t *bitmap;       /* Virtual address of the bitmap */
static uint64_t bitmap_phys;  /* Physical address of the bitmap */
```

`top_adress` follows the spelling used in the source. It represents the end of
the highest usable memory region reported by Limine.

### 9.4 Initialization algorithm

`pmm_init(mm, hhdm_offset)` performs these steps:

#### Step 1 — Find the top of usable RAM

Iterate over every memory-map entry and keep the highest
`base + length` among `LIMINE_MEMMAP_USABLE` entries.

```c
uint64_t end = e->base + e->length;
if (end > top_adress) {
    top_adress = end;
}
```

#### Step 2 — Calculate frame and bitmap sizes

```c
frame_count = top_adress / FRAME_SIZE;
bitmap_bytes = (frame_count + 7) / 8;
```

`FRAME_SIZE` is `4096`. `bitmap_bytes` rounds up to cover every frame bit.

#### Step 3 — Reserve space for the bitmap

The bitmap is placed in the first usable region that:

- starts at or above `0x100000` (1 MiB),
- is at least `bitmap_bytes` long.

```c
if (e->base < 0x100000)
    continue;
if (e->length < bitmap_bytes)
    continue;
bitmap_phys = e->base;
break;
```

If no suitable region exists, the function prints
`PMM: no space for bitmap!` and returns without initializing the rest of the
PMM.

The 1 MiB lower bound avoids the low memory area used by firmware and legacy
devices. The current code does not explicitly align `bitmap_phys` or account
for alignment padding in the size check; Limine normally reports page-aligned
usable regions, but a future version should make this explicit.

#### Step 4 — Mark every frame used

```c
for (uint64_t frame = 0; frame < frame_count; frame++) {
    bitmap_set(frame);
}
```

Starting from "everything used" means any frame not explicitly freed remains
reserved, including non-usable regions that were not enumerated.

#### Step 5 — Free usable frames

For each `LIMINE_MEMMAP_USABLE` entry:

```c
uint64_t first = (e->base + FRAME_SIZE - 1) / FRAME_SIZE;
uint64_t last = (e->base + e->length) / FRAME_SIZE;
```

`first` rounds the base up to the next frame boundary; `last` rounds the end
down. The loop clears bits for frames in `[first, last)`. This keeps partially
covered boundary frames marked used.

`last` is clamped to `frame_count` so a malformed map cannot write past the
bitmap.

#### Step 6 — Reserve the bitmap's own frames

```c
uint64_t bitmap_first = bitmap_phys / FRAME_SIZE;
uint64_t bitmap_last =
    (bitmap_phys + bitmap_bytes + FRAME_SIZE - 1) / FRAME_SIZE;
```

The bitmap may span more than one frame. Its entire range is marked used again
after the usable-region pass.

#### Step 7 — Reserve frame zero

```c
bitmap_set(0);
```

This prevents the allocator from returning physical address `0`, which is
useful for catching null-pointer mistakes and avoiding low-memory firmware
structures.

#### Step 8 — Count free frames

```c
uint64_t free_frames = 0;
for (uint64_t frame = 0; frame < frame_count; frame++) {
    if (!bitmap_test(frame)) {
        free_frames++;
    }
}
```

The result is printed as `PMM free frames`. This uses `bitmap_test()` and gives
a quick sanity check that the bitmap was populated.

### 9.5 Bitmap helpers

The helpers are `static inline` and operate on the file-scope bitmap:

```c
static inline void bitmap_set(uint64_t frame) {
    bitmap[frame / 8] |= (uint8_t)(1u << (frame % 8));
}

static inline void bitmap_clear(uint64_t frame) {
    bitmap[frame / 8] &= (uint8_t)~(1u << (frame % 8));
}

static inline bool bitmap_test(uint64_t frame) {
    return (bitmap[frame / 8] & (uint8_t)(1u << (frame % 8))) != 0;
}
```

Semantics:

- `bitmap_set(frame)` marks a frame used.
- `bitmap_clear(frame)` marks a frame free.
- `bitmap_test(frame)` returns `true` if the frame is used.

The helpers do not bounds-check `frame`. Callers must keep frame numbers below
`frame_count`.

### 9.6 Worked example

For QEMU with 256 MiB of RAM and the Limine memory map used during development:

| Value | Result |
| --- | --- |
| Highest usable end | `0x0FF6F000` |
| Frames | `0x0FF6F` = 65,391 |
| Bitmap bytes | `0x1FEE` = 8,174 |
| Bitmap physical address | `0x100000` |
| Bitmap virtual address | `0xFFFF800000100000` |
| Bitmap pages | 2 |
| Free frames after init | `0x0FE8B` = 65,163 |

The example free count varies with the Limine version and QEMU memory size
because the memory map itself changes.

### 9.7 Why a bitmap?

A bitmap is simple, compact, and predictable:

- 4 KiB frames require one bit each.
- 256 MiB of RAM needs about 8 KiB of bitmap.
- 4 GiB needs about 128 KiB.
- Finding a free frame is a linear scan, which is acceptable for an early
  kernel.
- The structure lives in physical memory, so it survives without a heap.

The allocator could maintain a "next free" hint to avoid rescanning from
frame zero on every allocation.

### 9.8 Allocator API

The PMM exposes three functions:

```c
uint64_t pmm_alloc_frame(void);
void pmm_free_frame(uint64_t phys);
uint64_t pmm_free_count(void);
```

`pmm_alloc_frame()`:

1. Returns `0` immediately if `free_frames` is zero.
2. Scans from frame 0 for the first frame whose bit is clear.
3. Marks the frame used with `bitmap_set()`.
4. Decrements `free_frames`.
5. Returns the physical address (`frame * 4096`).

The scan is linear. The implementation could keep a "next free" hint so
repeated allocations do not restart at frame 0.

`pmm_free_frame(phys)`:

1. Divides by `FRAME_SIZE` and validates that the address is page-aligned and
   within `frame_count`.
2. Rejects the free if `bitmap_test()` says the frame is already free, printing
   `PMM: double free!`.
3. Clears the bit with `bitmap_clear()`.
4. Increments `free_frames`.

`pmm_free_count()` returns the cached number of free frames.

The allocator is not thread-safe and does not zero frames. There is no
out-of-memory policy beyond returning `0`. These are acceptable limitations
while the kernel is single-core and has no scheduler.

### 9.9 Boot-time PMM exercise

`kmain` currently allocates three frames, frees the second, then allocates a
fourth frame to demonstrate reuse:

```c
uint64_t a = pmm_alloc_frame();
uint64_t b = pmm_alloc_frame();
uint64_t c = pmm_alloc_frame();

pmm_free_frame(b);

uint64_t d = pmm_alloc_frame();
```

With the example memory map, the addresses are:

```text
a = 0x0000000000060000
b = 0x0000000000061000
c = 0x0000000000062000
d = 0x0000000000061000
```

`d` reuses `b`'s frame because it is the lowest free frame after the free. The
first three frames remain allocated, so the free count drops from `0xFE8B` to
`0xFE88` — a net loss of three frames.

### 9.10 Page-table mapping

`vmm_init(hhdm_offset)` stores the HHDM offset used to access physical page
tables. Two operations modify the page tables that Limine created:

```c
int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags);
int vmm_unmap(uint64_t virt);
```

`vmm_map()` performs:

1. Validate that `virt` and `phys` are 4 KiB aligned, that `phys` fits the
   physical-address field, and that `PTE_HUGE` was not requested.
2. Read the PML4 physical address from CR3.
3. Walk PML4, PDPT, PD, and PT using bits 39–12 of `virt`.
4. Allocate and zero a new table from the PMM whenever an intermediate entry
   is not present.
5. Propagate `PTE_PRESENT` and `PTE_WRITABLE` through intermediate entries;
   propagate `PTE_USER` when a user mapping is requested.
6. Install the final entry as `phys | flags | PTE_PRESENT` and execute
   `invlpg` for the virtual address.

`vmm_unmap()` performs the same walk but never allocates tables:

1. Validate that `virt` is 4 KiB aligned.
2. Walk PML4, PDPT, PD, and PT.
3. Return `VMM_ERR_NOT_MAPPED` if any level is not present.
4. Return `VMM_ERR_HUGE` if the address is covered by a 2 MiB or 1 GiB page.
5. Clear the final 4 KiB entry and execute `invlpg`.

Empty page tables are left in place; unmapping does not return them to the
PMM. There is also no protection-change operation, and all page tables belong
to the single kernel address space.

Flag definitions live in `kernel/vmm.h`:

| Flag | Meaning |
| --- | --- |
| `PTE_PRESENT` | Entry is valid |
| `PTE_WRITABLE` | Page is writable |
| `PTE_USER` | Page is accessible from ring 3 |
| `PTE_HUGE` | Huge-page bit at PDPT/PD level |

`vmm_map()` returns `VMM_OK`, `VMM_ERR_INVALID`, `VMM_ERR_NOMEM`,
`VMM_ERR_HUGE`, or `VMM_ERR_NO_HHDM`. `vmm_unmap()` returns `VMM_OK`,
`VMM_ERR_INVALID`, `VMM_ERR_HUGE`, `VMM_ERR_NO_HHDM`, or
`VMM_ERR_NOT_MAPPED`.

`vmm_dump(virt)` walks the same four levels and prints each entry, the page
size, and the translated physical address. This is useful for confirming that
kernel, HHDM, and newly created mappings resolve as expected.

At boot, `kmain` runs a small mapping test. It allocates one frame, maps it at
`0xFFFF900000000000`, writes `0xCAFEBABE`, reads the value back through both
the new virtual mapping and the HHDM, dumps the page-table walk, unmaps the
page, dumps it again, and prints how many frames the operation consumed:

```text
via virt: 0x00000000CAFEBABE
via HHDM: 0x00000000CAFEBABE
WALK 0xFFFF900000000000
  -> 4KiB page, phys = 0x0000000000063000
unmapped
WALK 0xFFFF900000000000
   -> NOT PRESENT
frames used: 0x0000000000000004
```

The four frames cover the new PT, PD, PDPT, and the mapped data frame.
Unmapping clears the final entry but does not reclaim those tables, so the
frame count is unchanged. Addresses and counts can vary with the Limine
version and memory map.

---

## 10. Framebuffer, boot screen, and console

### 10.1 Framebuffer request

`kmain` checks the framebuffer response:

```c
if (framebuffer_request.response == NULL ||
    framebuffer_request.response->framebuffer_count < 1) {
    serial_write("CORTEX_OS: no framebuffer available\n");
    for (;;) {
        __asm__ volatile("hlt");
    }
}
```

It then uses the first framebuffer:

```c
fb = framebuffer_request.response->framebuffers[0];
```

The Limine framebuffer structure provides:

- `address` — virtual address of the framebuffer
- `width`, `height` — dimensions in pixels
- `pitch` — bytes per scanline
- `bpp` — bits per pixel

### 10.2 Pixel formats

`fb_putpixel()` supports:

| bpp | Pixel write |
| --- | --- |
| 32 | 32-bit word |
| 24 | 3 bytes in little-endian order |
| 16 | RGB565 conversion |
| other | ignored |

Each row starts at:

```c
uint8_t *row = (uint8_t *)fb->address + y * fb->pitch;
```

Using `pitch` rather than `width * bytes_per_pixel` is important because some
framebuffers pad each scanline.

The function bounds-checks `x` and `y` before writing, so callers can draw
partially off-screen without corrupting memory.

### 10.3 Drawing primitives

| Function | Purpose |
| --- | --- |
| `fb_putpixel(x, y, color)` | Write one pixel |
| `fb_getpixel(x, y)` | Read one pixel as `0xRRGGBB` |
| `fb_fill(color)` | Fill the entire screen |
| `fb_fill_rect(x, y, w, h, color)` | Fill a rectangle |
| `fb_glyph(c, x, y, scale, color, index)` | Draw one glitchy 8x8 glyph |
| `fb_title(s, x, y, scale, color)` | Draw a string as scaled glyphs |

The glyph renderer indexes `font8x8_basic[uc][row]` and tests one bit per
column. `fb_glyph()` also applies a small deterministic horizontal shear on
selected rows based on the glyph index, which gives the wordmark its glitchy
look.

`fb_title()` advances 10 scaled pixels per character: 8 pixels of glyph plus
2 pixels of tracking.

### 10.4 Splash composition

The splash consists of:

1. A black screen fill.
2. A red `CORTEX_OS` wordmark centered near the middle.
3. A heavy horizontal rule above the wordmark.
4. A segmented barcode beneath the wordmark.
5. Chunky corner brackets around the screen.
6. Black CRT scanlines every three pixels.

The scale is computed from the framebuffer width:

```c
uint32_t scale = (uint32_t)(fb->width / 150);
if (scale < 3) {
    scale = 3;
}
```

The renderer is deliberately brutalist: oversized type, thick rules, hard
corners, and no anti-aliasing.

### 10.5 Boot-screen transition

The boot screen is drawn first, then `kmain` waits for 36 PIT ticks (just under
two seconds at 18.2 Hz). After the wait, the kernel fills the screen black and
initializes the console over the whole usable area:

```c
uint64_t con_margin = 2 * scale;

console_init(con_margin, con_margin,
             fb->width - 2 * con_margin,
             fb->height - 2 * con_margin,
             red, black);
```

The transition is a hard cut: there is no fade or animation. If timer
interrupts fail, a bounded busy-wait prevents the boot screen from staying on
screen forever.

### 10.6 Framebuffer text console

The console is a character grid backed by the framebuffer:

- `CON_SCALE` is 2, so each glyph pixel becomes a 2x2 block.
- `CON_CELL_W` is 18 pixels: a 16-pixel glyph plus 2 pixels of tracking.
- `CON_CELL_H` is 20 pixels: a 16-pixel glyph plus 4 pixels of leading.
- The console clips its area to the framebuffer dimensions.
- The foreground is red and the background is black.

State is kept in file-scope variables:

```c
static uint64_t con_x0;
static uint64_t con_y0;
static uint64_t con_cols;
static uint64_t con_rows;
static uint64_t con_col;
static uint64_t con_row;
static uint32_t con_fg;
static uint32_t con_bg;
```

The console API is:

| Function | Purpose |
| --- | --- |
| `console_init(x, y, w, h, fg, bg)` | Define the console rectangle and clear it |
| `fb_char(c, px, py, fg, bg)` | Draw one clipped cell with background |
| `console_putc(c)` | Handle `\n`, `\r`, `\t`, wrapping, and scrolling |
| `console_write(s)` | Write a NUL-terminated string |
| `console_write_hex(value)` | Write a `0x`-prefixed 64-bit hex value |
| `console_clear()` | Clear the console rectangle and reset the cursor |
| `console_backspace()` | Erase the previous cell, including across wrapped rows |

`console_putc()` advances the column after each printable character. When the
column reaches `con_cols`, it wraps to column 0 and advances the row. When the
row reaches `con_rows`, `console_scroll()` copies every cell up by one line,
clears the last line, and keeps the cursor on the final row.

Scrolling uses `fb_getpixel()` and `fb_putpixel()`, so it works for all three
supported pixel formats without duplicating format-specific copy code. It is
not optimized for high frame rates; the console is a boot log, not a terminal
emulator.

### 10.7 Keyboard input and command line

Keyboard input is consumed by the main loop:

```c
for (;;) {
    char c;
    while (keyboard_getchar(&c)) {
        console_input_char(c);
    }
    __asm__ volatile("hlt");
}
```

`console_input_char()` maintains a 128-byte line buffer. Printable characters
are appended and echoed, backspace removes the last character, and enter
submits the line. `console_prompt()` resets the buffer and writes `> `.

`console_execute()` recognises these commands (case-insensitive):

| Command | Action |
| --- | --- |
| `HELP` | List available commands |
| `CLEAR` | Clear the console and reset the cursor |
| `MEM` | Print the current PMM free-frame count |
| `TICKS` | Print the PIT tick counter |
| `ECHO <text>` | Print the rest of the line |
| `HALT` | Disable interrupts and halt the CPU |

Unknown commands print an error and a reminder to run `HELP`. Line editing is
append-and-backspace only; arrow keys are ignored, so the cursor cannot move
inside an existing line.

Kernel diagnostics are still mirrored to serial. The framebuffer console is an
additional presentation path, not a replacement for the serial log.

---

## 11. Runtime call flow

### 11.1 Boot-time call graph

```text
Limine
  └── kmain
        ├── serial_init
        ├── LIMINE_BASE_REVISION_SUPPORTED
        ├── gdt_init
        │     └── gdt_load (assembly)
        ├── keyboard_init
        ├── idt_init
        │     ├── idt_set_gate × 48
        │     ├── pic_remap
        │     ├── idt_load (assembly)
        │     ├── lapic_disable
        │     └── sti
        ├── dump_memmap
        ├── pmm_init
        │     ├── bitmap_set / bitmap_clear
        │     └── bitmap_test
        ├── pmm_alloc_frame / pmm_free_frame
        ├── PIT programming
        ├── framebuffer boot screen
        ├── wait 36 timer ticks (~2 s)
        ├── console_init
        ├── console_write / console_write_hex
        ├── console_prompt
        └── loop: keyboard_getchar → console_input_char → hlt
```

### 11.2 Interrupt-time call flow

```text
CPU / PIC
  └── isrN (assembly stub)
        └── isr_common
              └── isr_dispatch
                    ├── exception_halt for vectors 0–31
                    └── IRQ handling for vectors 32–47
                          ├── ticks++ for IRQ0
                          ├── keyboard_handle_scancode(inb(0x60)) for IRQ1
                          └── EOI to PIC
```

No user-space transitions, scheduler, or deferred work run in interrupt
context yet.

---

## 12. Debugging

### 12.1 Serial output

The primary debugging tool is the serial log. Run QEMU with:

```bash
make run
```

or, without a graphical window:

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

To capture the log to a file:

```bash
timeout 15s qemu-system-x86_64 \
  -machine q35 \
  -m 256M \
  -cdrom build/cortex.iso \
  -boot d \
  -serial file:build/serial.log \
  -display none \
  -no-reboot
```

Then inspect `build/serial.log`.

### 12.2 Debug symbols

`-g` is enabled, so `build/kernel.elf` contains symbols. Useful commands:

```bash
file build/kernel.elf
readelf -h build/kernel.elf
readelf -S build/kernel.elf
objdump -d build/kernel.elf | less
nm -n build/kernel.elf | less
```

### 12.3 GDB with QEMU

Start QEMU with a GDB stub and a paused CPU:

```bash
qemu-system-x86_64 \
  -machine q35 \
  -m 256M \
  -cdrom build/cortex.iso \
  -boot d \
  -serial stdio \
  -display none \
  -no-reboot \
  -s -S
```

In another terminal:

```bash
gdb build/kernel.elf
```

Inside GDB:

```gdb
target remote :1234
break kmain
continue
```

Set breakpoints on subsystem entry points:

```gdb
break gdt_init
break idt_init
break pmm_init
break exception_halt
```

Useful GDB commands:

```gdb
info registers
x/16gx $rsp
x/32i $rip
bt
continue
```

### 12.4 QEMU monitor

QEMU's monitor can inspect the guest without GDB:

```bash
qemu-system-x86_64 \
  -machine q35 \
  -m 256M \
  -cdrom build/cortex.iso \
  -boot d \
  -serial stdio \
  -monitor stdio
```

Useful monitor commands:

```text
info registers
info mem
info mtree
xp /16gx 0x100000
```

### 12.5 Inspecting the ISO

```bash
xorriso -indev build/cortex.iso -find /
```

The ISO should contain:

```text
/boot/kernel
/boot/limine/limine.conf
/boot/limine/limine-bios.sys
/boot/limine/limine-bios-cd.bin
/boot/limine/limine-uefi-cd.bin
/EFI/BOOT/BOOTX64.EFI
```

---

## 13. Troubleshooting

### The build fails at the `ld` step

Check that `linker.ld` is present and that all objects listed in `OBJS` were
built. A clean build often fixes stale-object issues:

```bash
make clean
make
```

### `make run` cannot find QEMU

Install `qemu-system-x86_64` or ensure it is on `PATH`.

### `make run-uefi` fails to open OVMF

The Makefile expects:

```text
/usr/share/OVMF/OVMF_CODE_4M.fd
```

Find your firmware file:

```bash
find /usr/share -iname 'OVMF*CODE*.fd' 2>/dev/null
```

Update the `OVMF` variable in the Makefile if necessary.

### The kernel prints `unsupported Limine base revision`

The kernel requires Limine base revision 5. Ensure the vendored Limine binaries
match the `limine.h` header and rebuild the ISO.

### The kernel prints `PMM: no space for bitmap!`

No usable memory region at or above 1 MiB was large enough for the bitmap. This
can happen with an unusually small `-m` value or a malformed memory map. Try a
larger QEMU memory size, such as `-m 256M`.

### The kernel prints `warning: no timer IRQ observed`

The timer path is not delivering interrupts. Check:

- the IDT was loaded,
- the PIC was remapped,
- IRQ0 is unmasked (`0xFC` on the master data port),
- interrupts were enabled with `sti`,
- the PIT was programmed,
- the local APIC was disabled if Limine left it enabled.

### The screen is blank but serial works

The framebuffer request may have failed or the selected mode may not be
supported. Check the serial log for `no framebuffer available`. Try a different
QEMU display backend or the UEFI target.

### The kernel panics with an exception

The serial log prints the exception name, vector, RIP, and error code. Use
`objdump` or GDB to map the RIP to a source line:

```bash
addr2line -e build/kernel.elf -f -C 0xffffffff80001234
```

### The ISO boots in QEMU but not on real hardware

The project is only tested in QEMU. Real hardware may require different
framebuffer modes, firmware behavior, or memory maps. UEFI on real hardware
also requires the firmware to trust the boot path used by Limine.

---

## 14. Coding conventions

The source follows a few simple conventions:

- C files use 2-space indentation.
- Kernel headers use include guards (`GDT_H`, `IDT_H`, and so on).
- Public functions are declared in the matching `.h` file.
- Internal helpers are `static`.
- Inline port I/O helpers live in `kernel/io.h`.
- Assembly entry points are globally visible and typed with `.type`.
- Hardware constants are `#define` macros near the top of their file.
- Comments are used for hardware behavior and non-obvious arithmetic.
- Error paths print a serial message and halt or return rather than silently
  continuing.

The codebase intentionally avoids:

- libc dependencies,
- dynamic allocation in early boot,
- C++ or runtime features,
- complex build systems,
- generated code.

### Adding a new C file

1. Add `kernel/foo.c` and `kernel/foo.h`.
2. Add `$(BUILD)/foo.o` to `OBJS` in the `Makefile`.
3. Include the header from `kernel/main.c` or another subsystem.
4. Rebuild with `make`.

### Adding a new assembly file

1. Add `kernel/foo.S`.
2. Add `$(BUILD)/foo.o` to `OBJS`.
3. Declare the external symbols in the relevant C header.
4. Rebuild with `make`.

---

## 15. Current limitations

### Memory

- `vmm_map()` and `vmm_unmap()` only handle 4 KiB pages in the existing kernel
  address space. Empty page tables are not reclaimed, huge pages are not
  split, and there is no protection-change or per-process address-space
  support.
- No kernel heap.
- No memory protection or guard pages.
- The PMM assumes a single CPU and does not lock the bitmap.
- The PMM does not zero frames before handing them out.
- The PMM does not expose total frame count or other statistics.
- The bitmap placement assumes the chosen usable region is suitable without
  explicit alignment padding checks.

### Execution

- No user mode, syscalls, or process model.
- No scheduler or multitasking.
- No thread-local storage.
- No FPU/SSE context management.
- No stack canaries or runtime security hardening.

### Devices and I/O

- Keyboard support is limited to PS/2 scancode set 1.
- Extended scancodes such as arrows, function keys, and keypad enter are
  ignored, so the console has no cursor movement inside a line.
- No disk, filesystem, or block layer.
- No ACPI or device discovery.
- No APIC/IOAPIC or SMP support.
- No networking.
- No RTC or wall-clock time.

### Presentation

- The console has no cursor animation, colours beyond the configured
  foreground/background pair, or text attributes.
- The command line is single-line and append/backspace only; there is no
  command history or in-line cursor movement.
- Only the first framebuffer is used.
- The renderer supports 16/24/32 bpp but not palette or indexed modes.
- The boot screen is fixed and has no animation.
- Console scrolling redraws pixels one at a time and is not optimised for
  high-frequency output.

### Testing

- No unit tests.
- No automated boot test.
- No CI configuration.
- Testing is currently manual through QEMU and serial output.

---

## 16. Roadmap

Near-term:

- [x] Add `pmm_alloc_frame()` and `pmm_free_frame()`.
- [x] Add a framebuffer text console with wrapping and scrolling.
- [x] Add a boot screen that transitions to the console.
- [x] Decode keyboard scancodes and build an input queue.
- [x] Add a simple shell over the framebuffer console.
- [ ] Expose PMM statistics and bitmap state through a small API.
- [ ] Add bounds assertions to bitmap helpers.
- [ ] Add arrow-key line editing and command history.
- [ ] Add panic and assertion helpers.
- [ ] Add a boot-time self-test for the PMM.

Mid-term:

- [x] Build basic 4-level page-table mapping and unmapping.
- [ ] Add empty page-table reclamation, protection changes, and huge-page
  splitting.
- [ ] Build independent per-process address spaces.
- [ ] Add a kernel heap.
- [ ] Add ACPI table parsing.
- [ ] Add APIC/IOAPIC support.
- [ ] Add a scheduler and kernel threads.
- [ ] Add user mode and syscalls.
- [ ] Add a block device and filesystem.

Long-term:

- [ ] SMP support.
- [ ] Networking.
- [ ] Persistent configuration.
- [ ] Automated CI boot tests.
- [ ] Real-hardware testing.

---

## 17. License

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
| `0x3F8`–`0x3FF` | COM1 | Serial data and control |
| `0x20` / `0x21` | PIC master | Command / data |
| `0xA0` / `0xA1` | PIC slave | Command / data |
| `0x40`–`0x43` | 8254 PIT | Channel 0 and command |
| `0x60` | Keyboard controller | Scancode data port |
| `0x80` | Unused I/O port | Short I/O delay (`io_wait`) |

---

## Appendix B: Interrupt vectors

| Vector | Source | Handler |
| --- | --- | --- |
| 0 | Divide error | `exception_halt` |
| 1 | Debug | `exception_halt` |
| 2 | NMI | `exception_halt` |
| 3 | Breakpoint | `exception_halt` |
| 4 | Overflow | `exception_halt` |
| 5 | Bound range | `exception_halt` |
| 6 | Invalid opcode | `exception_halt` |
| 7 | Device not available | `exception_halt` |
| 8 | Double fault | `exception_halt` |
| 9 | Coprocessor overrun | `exception_halt` |
| 10 | Invalid TSS | `exception_halt` |
| 11 | Segment not present | `exception_halt` |
| 12 | Stack-segment fault | `exception_halt` |
| 13 | General protection fault | `exception_halt` |
| 14 | Page fault | `exception_halt` |
| 15 | Reserved | `exception_halt` |
| 16 | x87 FP exception | `exception_halt` |
| 17 | Alignment check | `exception_halt` |
| 18 | Machine check | `exception_halt` |
| 19 | SIMD FP exception | `exception_halt` |
| 20 | Virtualization exception | `exception_halt` |
| 21 | Control protection | `exception_halt` |
| 22–28 | Reserved | `exception_halt` |
| 29 | VMM communication | `exception_halt` |
| 30 | Security exception | `exception_halt` |
| 31 | Reserved | `exception_halt` |
| 32 | IRQ0 | PIT tick |
| 33 | IRQ1 | Keyboard scancode decoding |
| 34–39 | IRQ2–IRQ7 | Acknowledged, no device handler |
| 40–47 | IRQ8–IRQ15 | Acknowledged, no device handler |

Only IRQ0 and IRQ1 are unmasked. The other IRQ gates exist but should not fire
under the current PIC mask.

---

## Appendix C: Example boot log

The following is a representative QEMU boot log. Addresses, region sizes, and
frame counts vary with the Limine version, firmware, and QEMU memory size.

```text
CORTEX_OS: kernel entered via Limine
CORTEX_OS: GDT loaded
CORTEX_OS: keyboard input ready
CORTEX_OS: IDT loaded (IRQ0 timer, IRQ1 keyboard)
HHDM offset: 0xFFFF800000000000
0x0000000000001000 len 0x000000000005F000 BOOTLOADER_RECLAIMABLE
0x0000000000060000 len 0x000000000003F000 USABLE
0x000000000009FC00 len 0x0000000000000400 RESERVED
0x00000000000F0000 len 0x0000000000005000 RESERVED
0x00000000000F5000 len 0x0000000000001000 UNKNOWN
0x00000000000F6000 len 0x000000000000A000 RESERVED
0x0000000000100000 len 0x000000000FE32000 USABLE
0x000000000FF32000 len 0x0000000000002000 BOOTLOADER_RECLAIMABLE
0x000000000FF34000 len 0x0000000000008000 EXECUTABLE_AND_MODULES
0x000000000FF3C000 len 0x0000000000017000 BOOTLOADER_RECLAIMABLE
0x000000000FF53000 len 0x000000000001C000 USABLE
0x000000000FF6F000 len 0x0000000000070000 BOOTLOADER_RECLAIMABLE
0x000000000FFDF000 len 0x0000000000001000 RESERVED
0x000000000FFE0000 len 0x0000000000003000 UNKNOWN
0x000000000FFE3000 len 0x000000000001D000 RESERVED
0x00000000B0000000 len 0x0000000010000000 RESERVED
0x00000000FD000000 len 0x00000000003E8000 FRAMEBUFFER
0x00000000FED1C000 len 0x0000000000004000 RESERVED
0x00000000FFFC0000 len 0x0000000000040000 RESERVED
0x000000FD00000000 len 0x0000000300000000 RESERVED
PMM top adress: 0x000000000FF6F000
PMM frames: 0x000000000000FF6F
PMM bitmap bytes: 0x0000000000001FEE
PMM bitmap phys: 0x0000000000100000
PMM bitmap virt: 0xFFFF800000100000
PMM free frames: 0x000000000000FE8B
PMM test a: 0x0000000000060000
PMM test b: 0x0000000000061000
PMM text c: 0x0000000000062000
PMM test d: 0x0000000000061000
PMM free now: 0x000000000000FE88
CORTEX_OS: boot screen ready
CORTEX_OS: timer IRQ active
CORTEX_OS: framebuffer console ready
```

The last three lines confirm that the boot screen was drawn, a hardware timer
interrupt reached `isr_dispatch()`, and the framebuffer console became ready.
