# Writing programs for CORTEX_OS

Programs are freestanding x86-64 ELF64 executables (no libc). They live in
`programs/`, are built by `make`, and are packed into `initrd.tar`, which the
bootloader passes to the kernel as a Limine module. From the shell:

```
LS                list files in the initrd
CAT /HELLO.TXT    print a file
RUN /BIN/HELLO    run an ELF program
```

## Add a new program

1. Create `programs/myprog.c` with an `int main(void)` using `programs/lib/sys.h`.
2. Run `make` — the Makefile auto-discovers `programs/*.c`, builds each to
   `build/programs/<name>`, and adds it to the initrd as `bin/<name>`.
3. Boot the OS and type `run /bin/myprog`.

## Syscall ABI

| # | Name        | Registers                                   |
|---|-------------|---------------------------------------------|
| 0 | `exit`      | RAX=0, RDI=exit code                        |
| 1 | `putchar`   | RAX=1, RDI=char                             |
| 2 | `write`     | RAX=2, RDI=buffer, RSI=length               |

Use the inline helpers in `programs/lib/sys.h`. RAX is an output constraint
because `syscall` overwrites it with the return value.

## Boot paths

- `make run`       — BIOS boot (Limine loads kernel + initrd module)
- `make run-uefi`  — UEFI boot via the custom `efi/` bootloader
  (loads `/kernel.elf` and `/initrd.tar` from the FAT ESP, builds page tables,
  fills the Limine responses, then exits boot services and jumps to `kmain`).
