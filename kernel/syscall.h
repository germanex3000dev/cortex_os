#ifndef SYSCALL_H
#define SYSCALL_H

#include <stdint.h>

/* System call numbers (user-side ABI).
 * Syscalls clobber RCX and R11 (user RIP and RFLAGS are saved there by
 * SYSCALL).  All other registers are preserved by the kernel. */
#define SYSCALL_EXIT    0
#define SYSCALL_WRITE   1
#define SYSCALL_WRITE2  2
#define SYSCALL_OPEN    3
#define SYSCALL_READ    4
#define SYSCALL_CLOSE   5
#define SYSCALL_LIST    6
#define SYSCALL_STAT    7
#define SYSCALL_MPROTECT 8
#define SYSCALL_GETCHAR  9
#define SYSCALL_SAVE     10
#define SYSCALL_SYSINFO  11
#define SYSCALL_BRK      12
#define SYSCALL_MMAP     13
#define SYSCALL_MUNMAP   14

/* Data returned by sysinfo(11). Fixed layout so assembly programs can use it.
 * The first 104 bytes are the original v1 layout; newer fields are appended
 * and only copied when the caller supplies a larger buffer. */
#define SYSINFO_KERNEL_LEN 32
#define SYSINFO_CPU_LEN    48
#define SYSINFO_V1_SIZE    104
struct cortex_sysinfo {
  uint64_t ticks;                     /* PIT ticks since boot */
  uint64_t frames_total;              /* 4 KiB frames tracked by the PMM */
  uint64_t frames_free;
  char kernel[SYSINFO_KERNEL_LEN];
  char cpu[SYSINFO_CPU_LEN];
  uint64_t heap_used;                 /* kmalloc bytes in live blocks */
  uint64_t heap_free;                 /* kmalloc free bytes available */
  uint64_t proc_pages;                /* user pages mapped by this process */
  uint64_t proc_page_limit;           /* max pages this process may map */
};

/* User-visible protection flags for mprotect (addr, len, prot).  SYSTEM
 * mappings always keep PTE_USER; the kernel clears it only for PROT_NONE. */
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

/* Dispatched from syscall_stubs.S: num in RDI, args in RSI/RDX/RCX/R8. */
uint64_t syscall_dispatch(uint64_t num, uint64_t arg1, uint64_t arg2,
                          uint64_t arg3, uint64_t arg4);

/* Special return value from syscall_dispatch: do not return to user mode,
 * instead clean up the user address space and return to the kernel caller
 * of run_user_program().  Distinct from (uint64_t)-1 used for unknown
 * syscalls. */
#define SYSCALL_RESULT_EXIT ((uint64_t)-2)

/* Initialize EFER.SCE, STAR, LSTAR, SFMASK MSRs.  Must be called after
 * the GDT/TSS are set up. */
void syscall_init(void);

/*
 * Enter ring 3 via IRETQ.  Called from run_user_program() in main.c.
 *
 * pml4_phys : user PML4 physical address
 * stack_top : user stack top (RSP for IRETQ)
 * entry_rip : user entry RIP
 * kernel_rsp: kernel RSP to restore on exit (value after `call enter_ring3`)
 *
 * Switches CR3, builds the IRETQ frame (SS=0x1B, RSP=stack_top,
 * RFLAGS=0x202, CS=0x23, RIP=entry_rip), and enters ring 3.  Does not
 * return on the normal path.  When the user program exits or faults,
 * control comes back via syscall_exit_path or user_fault_return which
 * restore the kernel RSP and `ret` to the caller of run_user_program().
 */
void enter_ring3(uint64_t pml4_phys, uint64_t stack_top,
                 uint64_t entry_rip, uint64_t kernel_rsp);

/* Entered by IRETQ when a ring-3 fault kills the user process.  Restores
 * the kernel RSP and returns to run_user_program(). */
void user_fault_return(void);

/* The current kernel PML4 physical address (set by main.c after
 * vmm_kernel_init).  Needed to switch back after a user program runs. */
extern uint64_t kernel_pml4_phys;

/* Set to 1 by the exception handler or syscall exit path when a user
 * process is being terminated.  Checked by run_user_program. */
extern volatile int user_killed;

/* Exit status of the last user program: user_exited is 1 only if the
 * program reached the exit() syscall; user_exit_code then holds its code.
 * run_user_program() resets both before entering ring 3. */
extern volatile int user_exited;
extern volatile uint64_t user_exit_code;

#endif
