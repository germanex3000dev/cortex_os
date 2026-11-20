/* ------------------------------------------------------------------
 * User program that reads a kernel address to test the U/S bit rule.
 * Expects: page fault, not-present, user-mode (protection violation).
 * ------------------------------------------------------------------ */

.section .text
.global user_badread_start
.global user_badread_end

user_badread_start:
    /* Try to read from a kernel address. This should fault because
     * the user PML4 does not have PTE_USER on the kernel-half
     * intermediate entries (or the leaf has no PTE_USER). */
    mov 0xFFFFFFFF80000000, %rax    /* read from kernel address */
    mov $1, %rax
    mov %rax, %rdi
    mov $1, %rax                    /* syscall 1 = write_char */
    syscall
    mov $0, %rax
    syscall

user_badread_end:
