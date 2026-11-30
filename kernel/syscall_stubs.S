/* System call entry / ring-3 transition assembly. */

.section .text

/* ------------------------------------------------------------------ */
/* syscall_entry: entered from the CPU on a SYSCALL instruction.        */
/*   CPU state:  CS=0x08 (kernel), RIP=LSTAR, RSP=user RSP (unchanged   */
/*               by SYSCALL), RCX=user RIP, R11=user RFLAGS.            */
/*   SYSCALL conventions: RAX=syscall number, RDI=arg1, RSI=arg2,       */
/*               RDX=arg3, R10=arg4.                                    */
/* ------------------------------------------------------------------ */

.global syscall_entry
.type syscall_entry, @function
syscall_entry:
    /* Save user RSP (we are still on the user stack at this point). */
    mov %rsp, user_rsp_save(%rip)

    /* Switch to the kernel stack (same as tss.rsp0). */
    lea kstack_syscall_top(%rip), %rsp

    /* Save all user registers that C may clobber. */
    push %rax
    push %rcx
    push %r11
    push %rdi
    push %rsi
    push %rdx
    push %r10
    push %r8
    push %r9
    push %r12
    push %r13
    push %r14
    push %r15

    /* Remember stack pointer after pushes so we can clean up. */
    mov %rsp, syscall_stack_save(%rip)

    /* Set up C calling convention for syscall_dispatch(num, arg1, arg2,
     * arg3, arg4).
     * SYSCALL gave us: RAX=num, RDI=a1, RSI=a2, RDX=a3, R10=a4
     * C function expects: RDI=num, RSI=a1, RDX=a2, RCX=a3, R8=a4 */
    mov %r10, %r8    /* R8  = arg4 */
    mov %rax, %r9    /* R9  = num (temp) */
    mov %rdx, %r10   /* R10 = arg3 (temp) */
    mov %rsi, %rdx   /* RDX = arg2 */
    mov %rdi, %rsi   /* RSI = arg1 */
    mov %r9,  %rdi   /* RDI = num */
    mov %r10, %rcx   /* RCX = arg3 */

    call syscall_dispatch

    /* rax = return value. */
    mov %rax, syscall_ret_value(%rip)

    /* Check for exit: if the user called exit(), do not return to ring 3. */
    cmp $-2, %rax
    je syscall_exit_path

    /* Normal path: restore user registers and return with SYSRETQ. */
    mov syscall_stack_save(%rip), %rsp
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %r9
    pop %r8
    pop %r10
    pop %rdx
    pop %rsi
    pop %rdi
    pop %r11
    pop %rcx
    pop %rax

    mov syscall_ret_value(%rip), %rax
    mov user_rsp_save(%rip), %rsp

    sysretq
.size syscall_entry, . - syscall_entry

/* ------------------------------------------------------------------ */
/* syscall_exit_path: user called exit().  Clean up and return to       */
/* run_user_program()'s caller (the shell).                             */
/* ------------------------------------------------------------------ */
syscall_exit_path:
    /* Restore the kernel RSP saved before entering ring 3. */
    mov kernel_rsp_save(%rip), %rsp

    /* The user address space is destroyed next (in run_user_program), so
     * switch back to the kernel PML4 first; the user PML4 frame is freed
     * below. */
    mov kernel_pml4_save(%rip), %rax
    mov %rax, %cr3

    /* The kernel was entered via SYSCALL, which SFMASK masks IF, DF and
     * TF.  Re-enable interrupts so the shell runs with IF set, as it did
     * before the user program started. */
    sti

    /* restore callee saved registers pushed by enter_ring3
     * user program clobbered them. */
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret                          /* pop return address from `call enter_ring3` */
.size syscall_exit_path, . - syscall_exit_path

/* ------------------------------------------------------------------ */
/* enter_ring3: called from run_user_program() to enter ring 3 via      */
/* IRETQ.  Does not return on the normal path.                          */
/*   rdi = user PML4 physical address                                   */
/*   rsi = user stack top                                               */
/*   rdx = user entry RIP                                               */
/*   rcx = unused (reserved)                                            */
/* ------------------------------------------------------------------ */

.global enter_ring3
.type enter_ring3, @function
enter_ring3:
    /* Preserve the SysV callee-saved registers
     * so that the the user program is free to clobber them,
     * and run_program expects them intact */
    push %rbx
    push %rbp
    push %r12
    push %r13
    push %r14
    push %r15

    /* Save the current RSP for return.
     * The exit paths pop the registers above,
     * then `ret` pops the return address from `call enter_ring3` */
    mov %rsp, kernel_rsp_save(%rip)

    /* Save the current (kernel) PML4 so we can switch back. */
    mov %cr3, %rax
    mov %rax, kernel_pml4_save(%rip)

    /* Build the IRETQ frame BEFORE switching CR3: after the switch, the
     * push instructions would access the kernel stack address through the
     * user page tables, which don't map it yet. */
    pushq $0x1B            /* SS = USER_DS (ring 3) */
    pushq %rsi             /* RSP = user stack top */
    pushq $0x202           /* RFLAGS = IF set */
    pushq $0x23            /* CS = USER_CS (ring 3) */
    pushq %rdx             /* RIP = user entry point */

    /* Switch to the user address space. */
    mov %rdi, %cr3

    iretq                  /* enter ring 3, never returns normally */
.size enter_ring3, . - enter_ring3

/* ------------------------------------------------------------------ */
/* user_fault_return: entered via IRETQ from the exception handler      */
/* when a ring-3 fault occurs.  The handler has modified the interrupt  */
/* frame to point here with CS=0x08 (kernel mode).  Restore the kernel  */
/* RSP and return to run_user_program()'s caller.                       */
/* ------------------------------------------------------------------ */

.global user_fault_return
.type user_fault_return, @function
user_fault_return:
    /* The user address space is destroyed next (in run_user_program), so
     * switch back to the kernel PML4 first; the user PML4 frame is freed
     * below.  (RFLAGS was rewritten to 0x202 by exception_halt, so IF is
     * already set in kernel mode.) */
    mov kernel_pml4_save(%rip), %rax
    mov %rax, %cr3

    /* Restore the kernel RSP saved before entering ring 3. */
    mov kernel_rsp_save(%rip), %rsp

    /* Restore the callee saved registers pushed by enter_ring3 */
    pop %r15
    pop %r14
    pop %r13
    pop %r12
    pop %rbp
    pop %rbx
    ret                          /* pop return address from `call enter_ring3` */
.size user_fault_return, . - user_fault_return

/* ------------------------------------------------------------------ */
/* Data                                                               */
/* ------------------------------------------------------------------ */

.section .bss
.align 16
.global kstack_syscall_top

/* Kernel stack used by syscall_entry (same physical pages as tss.rsp0). */
kstack_syscall:
    .zero 16384
kstack_syscall_top:

/* Saved user RSP during syscall (so we can restore it before SYSRETQ). */
.align 8
user_rsp_save:
    .zero 8

/* Stack pointer after pushing registers in syscall_entry (for cleanup). */
.align 8
syscall_stack_save:
    .zero 8

/* Return value from syscall_dispatch. */
.align 8
syscall_ret_value:
    .zero 8

/* Kernel RSP saved before entering ring 3 (for return to run_user_program). */
.align 8
kernel_rsp_save:
    .zero 8

/* Saved kernel PML4 (to switch back after user program). */
.align 8
kernel_pml4_save:
    .zero 8
