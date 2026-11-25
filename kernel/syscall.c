#include "console.h"
#include "gdt.h"
#include "idt.h"
#include "io.h"
#include "pmm.h"
#include "serial.h"
#include "syscall.h"
#include "vmm.h"

#include <stddef.h>
#include <stdint.h>

/* Defined in syscall.S */
extern void syscall_entry(void);

/* Current kernel PML4 physical address, set by main.c. */
uint64_t kernel_pml4_phys = 0;

/* Set to 1 when a user process is being terminated. */
volatile int user_killed = 0;

/* Exit status of the most recent user program.  user_exited distinguishes a
 * clean exit() from termination by fault (user_fault_return path), which
 * never reaches SYSCALL_EXIT. */
volatile int user_exited = 0;
volatile uint64_t user_exit_code = 0;

/* EFER MSR bits. */
#define MSR_EFER    0xC0000080
#define EFER_SCE    (1ULL << 0)  /* SYSCALL enable */
#define EFER_LME    (1ULL << 8)  /* Long mode enable (set by CPU) */
#define EFER_NXE    (1ULL << 11) /* No-execute enable */

/* SYSCALL MSRs. */
#define MSR_STAR    0xC0000081
#define MSR_LSTAR   0xC0000082
#define MSR_SFMASK  0xC0000084

/* SFMASK: clear IF, DF, TF when entering kernel via SYSCALL. */
#define SFMASK_VALUE 0x700ULL

static uint64_t rdmsr(uint32_t msr) {
  uint32_t low;
  uint32_t high;
  __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
  return ((uint64_t)high << 32) | low;
}

static void wrmsr(uint32_t msr, uint64_t value) {
  __asm__ volatile("wrmsr"
                   :
                   : "c"(msr), "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32)));
}

void syscall_init(void) {
  uint64_t efer = rdmsr(MSR_EFER);
  serial_write("SYSCALL: EFER before: ");
  serial_write_hex(efer);
  serial_write("\n");

  /* Enable SYSCALL/SYSRET (SCE), keep LME and NXE. */
  efer |= EFER_SCE;
  wrmsr(MSR_EFER, efer);

  /* STAR:
   *   [47:32] = 0x08  -> SYSCALL loads CS=0x08, SS=0x10 (kernel)
   *   [63:48] = 0x10  -> SYSRET loads CS=0x20|3=0x23, SS=0x18|3=0x1B (user)
   */
  wrmsr(MSR_STAR, ((uint64_t)0x10 << 48) | ((uint64_t)0x08 << 32));

  /* LSTAR = entry point of the SYSCALL handler. */
  wrmsr(MSR_LSTAR, (uint64_t)syscall_entry);

  /* SFMASK: mask IF, DF, TF in kernel mode. */
  wrmsr(MSR_SFMASK, SFMASK_VALUE);

  efer = rdmsr(MSR_EFER);
  serial_write("SYSCALL: EFER after: ");
  serial_write_hex(efer);
  serial_write(" (SCE=");
  serial_write((efer & EFER_SCE) ? "1" : "0");
  serial_write(")\n");
}

/* ---- syscall_dispatch ------------------------------------------------- */

uint64_t syscall_dispatch(uint64_t num, uint64_t arg1, uint64_t arg2,
                          uint64_t arg3, uint64_t arg4) {
  (void)arg3; /* reserved */
  (void)arg4; /* reserved */
  switch (num) {
  case SYSCALL_EXIT:
    serial_write("USER: exit syscall (code ");
    serial_write_hex(arg1);
    serial_write(")\n");
    user_exit_code = arg1;
    user_exited = 1;
    return SYSCALL_RESULT_EXIT;

  case SYSCALL_WRITE:
    kputchar((char)arg1);
    return 0;

  case SYSCALL_WRITE2: {
    /* write(buf, len): validate the user pointer by walking the *current*
     * page tables (we run on the user's CR3), then print byte by byte.
     * The walk guarantees each page is present and user-accessible, so the
     * dereference below cannot fault. */
    uint64_t len = arg2;
    if (arg1 >= USER_VMA_LIMIT || len > USER_VMA_LIMIT ||
        arg1 + len < arg1 || arg1 + len > USER_VMA_LIMIT) {
      serial_write("USER: write2 bad pointer\n");
      return (uint64_t)-1;
    }

    const char *buf = (const char *)arg1;
    for (uint64_t i = 0; i < len; i++) {
      uint64_t phys;
      uint64_t flags;
      if (vmm_translate((uint64_t)(buf + i), &phys, &flags) != VMM_OK ||
          (flags & PTE_USER) == 0) {
        serial_write("USER: write2 unmapped page\n");
        return (uint64_t)-1;
      }
      kputchar(buf[i]);
    }
    return len;
  }

  default:
    serial_write("USER: unknown syscall ");
    serial_write_hex(num);
    serial_write("\n");
    return (uint64_t)-1;
  }
}

/* ---- syscall_dispatch ------------------------------------------------- */