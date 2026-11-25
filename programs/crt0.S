/* Minimal C runtime for cortex_os user programs.
 * The kernel enters at _start with a user stack; no argc/argv yet.
 * main() is called with no arguments; its return value becomes exit code. */
.section .text
.global _start
.type _start, @function
_start:
    xor %rbp, %rbp
    and $-16, %rsp
    call main
    mov %eax, %edi          /* exit code = main's return value */
    xor %eax, %eax          /* SYS_EXIT */
    syscall
1:  hlt
    jmp 1b
.size _start, . - _start
