# Writing programs for CORTEX_OS

Programs are freestanding x86-64 ELF64 executables (no libc). They live in
`programs/`, are built by `make`, and are packed into `initrd.tar`, which the
bootloader passes to the kernel as a Limine module. From the shell:

```
LS                          list files in the initrd
CAT /HELLO.TXT              print a file (shell built-in)
RUN /BIN/HELLO              run an ELF program
RUN /BIN/CAT /HELLO.TXT     run a program with arguments
```

Programs can also read the initrd themselves with the `open`/`read`/`close`
syscalls — `programs/cat.c` and `programs/ls.c` are working examples.

## Add a new program

1. Create `programs/myprog.c` with an `int main(int argc, char **argv)` using
   `programs/lib/sys.h`. `argc`/`argv` are filled in by the kernel from the
   shell command line (argv[0] is the program path).
2. Run `make` — the Makefile auto-discovers `programs/*.c`, builds each to
   `build/programs/<name>`, and adds it to the initrd as `bin/<name>`.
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

- The initrd is **read-only**: `open` only finds existing files; there is no
  `write`-to-file syscall (syscall 2 writes to the console).
- At most 8 files can be open at once per program.
- User pointers are validated by walking the current page tables before any
  data is copied, so bad pointers return -1 instead of faulting the kernel.
- Paths are case-sensitive and may start with `/`.

## Kernel-side implementation

- `kernel/kmalloc.c` — tiny bump heap with a first-fit free list (backing the
  fd table's path copies).
- `kernel/process.c` — the current process's fd table and initrd file ops.
- `kernel/syscall.c` — dispatch, user-pointer validation, and copy helpers.
- `kernel/main.c` — builds the initial `argc`/`argv`/`envp` user stack and
  enters ring 3.

## Boot paths

- `make run`       — BIOS boot (Limine loads kernel + initrd module)
- `make run-uefi`  — UEFI boot via the custom `efi/` bootloader
  (loads `/kernel.elf` and `/initrd.tar` from the FAT ESP, builds page tables,
  fills the Limine responses, then exits boot services and jumps to `kmain`).
