# Writing programs for CORTEX_OS

Programs are freestanding x86-64 ELF64 executables (no libc). They live in
`programs/`, are built by `make`, and are packed into `initrd.tar`, which the
bootloader passes to the kernel as a Limine module. From the shell:

```
ls                          list files in the initrd
cat /hello.txt              print a file (shell built-in)
run /bin/hello              run an ELF program
run /bin/cat /hello.txt     run a program with arguments
run /bin/edit               edit /notes.txt (ESC saves and quits)
run /bin/asmfetch           print system information as raw text
```

Programs can also read the initrd themselves with the `open`/`read`/`close`
syscalls - `programs/c/cat.c` and `programs/c/ls.c` are working examples.

## The tiny editor

`programs/asm/edit.S` is a 288-byte ELF64 editor built from hand-written assembly
(no crt0, no libc). It prints the file it opens, echoes what you type, handles
Backspace, and saves on **ESC**:

```
run /bin/edit              # opens /notes.txt by default
run /bin/edit /hello.txt   # or an explicit path
```

It is append-only once a line is committed (like `mini`): there is no cursor
movement, scrollback, or undo. The buffer is 512 bytes and `.bss`, so it adds
zero bytes to the executable. Saving overwrites the file's tar block in RAM;
it is lost on reboot. Type `ESC` (not Ctrl-D) because the OS keyboard map has
no Ctrl combinations.

## System info

`programs/asm/asmfetch.S` is the CORTEX_OS port of the Linux `asmfetch`: pure
assembly, no logo, just raw text. It uses `sysinfo` (11), which fills a fixed
104-byte struct:

```
offset 0   ticks        PIT ticks since boot
offset 8   frames_total 4 KiB frames tracked by the PMM
offset 16  frames_free  free frames
offset 24  kernel[32]   "CORTEX_OS"
offset 56  cpu[48]      CPU brand from cpuid, or "x86-64"
```

`run /bin/asmfetch` prints a user/host line, OS, kernel, uptime, memory
(used / total MiB) and CPU. It is about 571 bytes. The struct is defined in
both `kernel/syscall.h` and `programs/lib/sys.h` (`sys_sysinfo()` for C).

## Add a new program

1. Create `programs/c/myprog.c` (C) or `programs/asm/myprog.S` (assembly) with
   `int main(int argc, char **argv)` using `programs/lib/sys.h` (C only).
   `argc`/`argv` are filled in by the kernel from the shell command line
   (argv[0] is the program path).
2. Run `make` - the Makefile auto-discovers `programs/c/*.c` and
   `programs/asm/*.S` (except `crt0.S`), builds each to
   `build/programs/<name>`, and adds it to the initrd as `bin/<name>`. C
   programs use `crt0.S` and `programs/linker.ld`; assembly programs link with
   `ld -s -N` for a minimal image.
3. Boot the OS and type `run /bin/myprog arg1 arg2`.

## Syscall ABI

Syscalls use the `syscall` instruction. RAX holds the number; RDI/RSI/RDX hold
up to three arguments. RCX and R11 are clobbered. All other registers are
preserved. RAX is also the return value, so it must be an **output** constraint
in inline asm (otherwise the compiler may only set it once before a loop).

| # | Name      | Arguments (RDI, RSI, RDX)           | Returns                       |
|---|-----------|-------------------------------------|-------------------------------|
| 0 | `exit`    | exit code                           | does not return               |
| 1 | `putchar` | character value                     | 0                             |
| 2 | `write`   | buffer, length                      | bytes written, or -1          |
| 3 | `open`    | path (NUL-terminated)               | fd (0-7) or -1                |
| 4 | `read`    | fd, buffer, length                  | bytes read (0 = EOF) or -1    |
| 5 | `close`   | fd                                  | 0 or -1                       |
| 6 | `list`    | index, buffer, length               | path length or -1 (past end)  |
| 7 | `stat`    | path, pointer to uint64_t size      | 0 or -1                       |
| 8 | `mprotect` | addr, len, PROT_* flags            | 0 or -1                       |
| 9 | `getchar` | -                                  | next char, or -1 if none      |
| 10 | `save`   | fd, buffer, length                  | 0 or -1                       |
| 11 | `sysinfo`| buffer, size                       | 0 or -1                       |

Use the inline helpers in `programs/lib/sys.h`:

```c
int fd = sys_open("/hello.txt");
if (fd >= 0) {
  char buf[128];
  long n = sys_read(fd, buf, sizeof(buf));
  if (n > 0) sys_write(buf, (uint64_t)n);
  sys_close(fd);
}
```

Notes:

- Syscall 2 writes to the **console**, not to a file. `save` (10) overwrites an
  already-open initrd file in memory (up to its 512-byte tar block); there is
  no file creation and nothing survives a reboot.
- `getchar` (9) is non-blocking: it polls the PS/2 queue, then COM1. A program
  that wants input must loop until it returns something other than -1.
- At most 8 files can be open at once per program.
- User pointers are validated by walking the current page tables before any
  data is copied, so bad pointers return -1 instead of faulting the kernel.
- Paths are case-sensitive and may start with `/`.

## Kernel-side implementation

- `kernel/kmalloc.c` - tiny bump heap with a first-fit free list (backing the
  fd table's path copies).
- `kernel/process.c` - the current process's fd table and initrd file ops.
- `kernel/syscall.c` - dispatch, user-pointer validation, and copy helpers.
- `kernel/main.c` - builds the initial `argc`/`argv`/`envp` user stack and
  enters ring 3.

## Boot paths

- `make run`       - BIOS boot (Limine loads kernel + initrd module)
- `make run-uefi`  - UEFI boot via the custom `efi/` bootloader
  (loads `/kernel.elf` and `/initrd.tar` from the FAT ESP, builds page tables,
  fills the Limine responses, then exits boot services and jumps to `kmain`).
