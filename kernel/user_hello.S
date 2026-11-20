/* ------------------------------------------------------------------
 * First ring-3 user program: prints "Hello from ring 3!\n" one char
 * at a time via syscall 1 (write_char), then exits via syscall 0.
 * ------------------------------------------------------------------ */

.section .text
.global user_hello_start
.global user_hello_end

user_hello_start:
    mov $72, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $101, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $108, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $108, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $111, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $32, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $102, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $114, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $111, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $109, %rax
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $32, %rax    # space
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $114, %rax   # r
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $105, %rax   # i
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $110, %rax   # n
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $103, %rax   # g
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $32, %rax    # space
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $51, %rax    # 3
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $33, %rax    # !
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $10, %rax    # \n
    mov %rax, %rdi
    mov $1, %rax
    syscall

    mov $0, %rax
    mov $0, %rdi
    syscall

user_hello_end:

msg:
    .ascii "Hello from ring 3!\n"
    .byte 0
msglen = . - msg
