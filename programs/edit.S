/* edit - the smallest useful text editor for CORTEX_OS.
 *
 * Freestanding x86-64 assembly, syscalls only. Built with `ld -s -N`, so the
 * whole program is one RWX PT_LOAD and the 512-byte buffer is NOBITS (.bss):
 * it costs zero bytes in the ELF file.
 *
 *   run /bin/edit              edits /notes.txt
 *   run /bin/edit /hello.txt   edits an existing initrd file
 *
 * Type normally, Backspace to erase; press ESC to save and exit. Saving
 * overwrites the file in memory (the initrd is RAM-backed and read-only at
 * boot, but the save syscall writes into its 512-byte data block).
 */
.intel_syntax noprefix

.equ SYS_EXIT,    0
.equ SYS_PUTCHAR, 1
.equ SYS_WRITE,   2
.equ SYS_OPEN,    3
.equ SYS_READ,    4
.equ SYS_GETCHAR, 9
.equ SYS_SAVE,   10

.section .text
.global _start
_start:
    cmp qword ptr [rsp], 2      # argc >= 2 ?
    mov r15, [rsp+16]           # argv[1] = path
    jge 1f
    lea r15, [rip+defname]      # default /notes.txt
1:
    mov rdi, r15
    mov eax, SYS_OPEN
    syscall
    mov rbx, rax                # fd

    lea r14, [rip+buf]          # r14 = buffer

    # Load the existing file (one read, 512 bytes max).
    mov eax, SYS_READ
    mov rdi, rbx
    mov rsi, r14
    mov edx, 512
    syscall
    mov r12, rax                # r12 = length

    # Show the file before editing.
    mov eax, SYS_WRITE
    mov rdi, r14
    mov rsi, r12
    syscall

loop:
    mov eax, SYS_GETCHAR
    syscall
    cmp eax, -1                 # no key waiting
    je loop
    cmp al, 27                  # ESC = save and quit
    je save
    cmp al, 8                   # Backspace
    je back
    cmp r12, 511                # buffer full
    jge loop
    mov [r14+r12], al
    inc r12
    mov edi, eax                # echo the typed character
    jmp echo

back:
    test r12, r12
    jz loop
    dec r12
    mov edi, 8                  # putchar('\b') erases on the console
echo:
    mov eax, SYS_PUTCHAR
    syscall
    jmp loop

save:
    mov rdi, rbx                # fd from open()
    mov rsi, r14                # write() left the length in rsi
    mov rdx, r12
    mov eax, SYS_SAVE
    syscall
    xor edi, edi
    xor eax, eax                # SYS_EXIT
    syscall

.section .rodata
defname: .ascii "/notes.txt\0"

.bss
.lcomm buf, 512
