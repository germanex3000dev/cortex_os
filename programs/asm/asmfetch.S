/* asmfetch - a CORTEX_OS port of ~/code/asmfetch, raw text only.
 *
 * No libc, no files to parse: one sysinfo(11) call supplies the PIT tick
 * count, PMM frame counts, and the CPU brand string (via cpuid in kernel).
 * Built like the other hand-written programs: `ld -s -N`, no crt0.
 *
 *   run /bin/asmfetch
 */
.intel_syntax noprefix

.equ SYS_EXIT,    0
.equ SYS_PUTCHAR, 1
.equ SYS_WRITE,   2
.equ SYS_SYSINFO, 11
.equ INFO_SIZE,   104

.section .text
.global _start
_start:
    lea rdi, [rip+info]
    mov esi, INFO_SIZE
    mov eax, SYS_SYSINFO
    syscall

    mov rdi, offset userhost
    call print
    mov rdi, offset lbl_os
    call print
    lea rdi, [rip+info+24]          # kernel[] from sysinfo
    call print
    mov rdi, offset nl
    call print
    mov rdi, offset lbl_kernel
    call print

    # Uptime: PIT ticks / 18 = seconds, then / 60 = minutes.
    mov rdi, offset lbl_up
    call print
    mov rax, [rip+info]             # ticks
    xor edx, edx
    mov ecx, 18
    div rcx                         # rax = seconds
    xor edx, edx
    mov ecx, 60
    div rcx                         # rax = minutes, rdx = seconds
    mov r12, rax
    mov r13, rdx
    mov rdi, r12
    call print_uint
    mov rdi, offset minstr
    call print
    mov rdi, r13
    call print_uint
    mov rdi, offset secstr
    call print

    # Memory: frames are 4 KiB, so 256 frames = 1 MiB.
    mov rdi, offset lbl_mem
    call print
    mov rax, [rip+info+8]           # total frames
    sub rax, [rip+info+16]          # minus free frames
    shr rax, 8                      # used MiB
    mov r12, rax
    mov rdi, r12
    call print_uint
    mov rdi, offset slash
    call print
    mov rax, [rip+info+8]
    shr rax, 8                      # total MiB
    mov r12, rax
    mov rdi, r12
    call print_uint
    mov rdi, offset mib
    call print

    # CPU brand string from sysinfo (48 bytes at offset 56).
    mov rdi, offset lbl_cpu
    call print
    lea rdi, [rip+info+56]
    call print
    mov rdi, offset nl
    call print

    xor edi, edi
    xor eax, eax                    # SYS_EXIT
    syscall

# rdi = NUL-terminated string
print:
    mov r10, rdi
.lp:
    cmp byte ptr [r10], 0
    je .done
    inc r10
    jmp .lp
.done:
    sub r10, rdi
    mov rsi, r10
    mov eax, SYS_WRITE
    syscall
    ret

# rdi = unsigned 64-bit value
print_uint:
    mov rax, rdi
    lea r9, [rip+digits+21]
    mov byte ptr [r9], 0
    mov r11, 10
.loop:
    xor edx, edx
    div r11
    add dl, '0'
    dec r9
    mov [r9], dl
    test rax, rax
    jnz .loop
    mov rdi, r9
    jmp print

.section .rodata
userhost:  .ascii "cortex@cortex_os\n\0"
lbl_os:    .ascii "OS: \0"
lbl_kernel:.ascii "Kernel: CORTEX x86-64\n\0"
lbl_up:    .ascii "Uptime: \0"
minstr:    .ascii "m \0"
secstr:    .ascii "s\n\0"
lbl_mem:   .ascii "Memory: \0"
slash:     .ascii " / \0"
mib:       .ascii " MiB\n\0"
lbl_cpu:   .ascii "CPU: \0"
nl:        .ascii "\n\0"

.bss
info:   .zero 104
digits: .zero 22
