/* Minimal C runtime for cortex_os user programs.
 * The kernel enters at _start with RSP pointing at the argument block:
 *   [argc][argv[0..argc-1]][NULL][envp NULL][strings...]
 * main(argc, argv) is called; its return value becomes the exit code. */
.section .text
.global _start
.type _start, @function
_start:
    mov (%rsp), %rdi          /* argc */
    lea 8(%rsp), %rsi         /* argv */
    xor %rbp, %rbp
    and $-16, %rsp            /* align the stack before the call */
    call main
    mov %eax, %edi            /* exit code = main's return value */
    xor %eax, %eax            /* SYS_EXIT */
    syscall
1:  hlt
    jmp 1b
.size _start, . - _start
