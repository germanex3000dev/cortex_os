#include "console.h"
#include "gdt.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "kmalloc.h"
#include "pmm.h"
#include "process.h"
#include "serial.h"
#include "syscall.h"
#include "vmm.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Defined in syscall_stubs.S */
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

#define USER_PATH_MAX 256
#define SYS_SCRATCH_SIZE 512

/* Scratch buffers.  Syscalls run with IF=0 and there is only one process,
 * so no locking is needed. */
static char sys_path[USER_PATH_MAX];
static uint8_t sys_scratch[SYS_SCRATCH_SIZE];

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

/* Bit 63 of a PTE only means "no-execute" when EFER.NXE is set. */
static bool nx_enabled(void) {
  return (rdmsr(MSR_EFER) & EFER_NXE) != 0;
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

/* ---- user pointer checks ------------------------------------------------ */

/* Validate a whole user buffer by walking the current (user) page tables.
 * Every page must be present and marked USER; for writes it must also be
 * writable.  With SMAP disabled, dereferencing the address afterwards is
 * safe. */
static int user_range_ok(uint64_t vaddr, uint64_t len, bool for_write) {
  if (len == 0) {
    return 0;
  }
  if (vaddr >= USER_VMA_LIMIT || len > USER_VMA_LIMIT ||
      vaddr + len < vaddr || vaddr + len > USER_VMA_LIMIT) {
    return -1;
  }

  uint64_t first = vaddr & ~(PAGE_SIZE - 1);
  uint64_t last = (vaddr + len - 1) & ~(PAGE_SIZE - 1);
  for (uint64_t page = first;; page += PAGE_SIZE) {
    if (!process_ensure_page(page, for_write)) {
      return -1;
    }
    if (page == last) {
      break;
    }
  }
  return 0;
}

/* Like user_range_ok, but only requires the pages to be present and inside
 * user space.  mprotect uses this so a page made PROT_NONE (PTE_USER cleared)
 * can later be restored; the caller has already bounded the range. */
static int user_range_mapped(uint64_t vaddr, uint64_t len) {
  if (len == 0) {
    return -1;
  }
  if (vaddr >= USER_VMA_LIMIT || len > USER_VMA_LIMIT ||
      vaddr + len < vaddr || vaddr + len > USER_VMA_LIMIT) {
    return -1;
  }

  uint64_t first = vaddr & ~(PAGE_SIZE - 1);
  uint64_t last = (vaddr + len - 1) & ~(PAGE_SIZE - 1);
  for (uint64_t page = first;; page += PAGE_SIZE) {
    uint64_t phys;
    uint64_t flags;
    if (vmm_translate(page, &phys, &flags) != VMM_OK) {
      return -1;
    }
    if (page == last) {
      break;
    }
  }
  return 0;
}

static int copy_from_user(void *dst, uint64_t user_src, uint64_t len) {
  if (user_range_ok(user_src, len, false) != 0) {
    return -1;
  }
  uint8_t *d = (uint8_t *)dst;
  const uint8_t *s = (const uint8_t *)user_src;
  for (uint64_t i = 0; i < len; i++) {
    d[i] = s[i];
  }
  return 0;
}

static int copy_to_user(uint64_t user_dst, const void *src, uint64_t len) {
  if (user_range_ok(user_dst, len, true) != 0) {
    return -1;
  }
  uint8_t *d = (uint8_t *)user_dst;
  const uint8_t *s = (const uint8_t *)src;
  for (uint64_t i = 0; i < len; i++) {
    d[i] = s[i];
  }
  return 0;
}

/* Copy a NUL-terminated string from user space into sys_path. */
static int user_path(uint64_t uaddr) {
  for (uint64_t i = 0; i < USER_PATH_MAX; i++) {
    uint8_t c;
    if (copy_from_user(&c, uaddr + i, 1) != 0) {
      return -1;
    }
    sys_path[i] = (char)c;
    if (c == 0) {
      return 0;
    }
  }
  return -1; /* path too long */
}

/* Only pass characters the console can render or act on to user programs.
 * Without this, a stray byte on COM1 becomes an echoed '?' in an editor. */
static bool input_char_ok(uint8_t c) {
  return c == '\b' || c == '\t' || c == '\n' || c == 27 ||
         (c >= 32 && c <= 126);
}

/* ---- system information ------------------------------------------------- */

static void sys_str_copy(char *dst, uint64_t cap, const char *src) {
  uint64_t i = 0;
  while (i + 1 < cap && src[i] != '\0') {
    dst[i] = src[i];
    i++;
  }
  dst[i] = '\0';
}

/* CPU brand string via cpuid leaves 0x80000002..4 (48 bytes). */
static void sys_cpu_brand(char *dst, uint64_t cap) {
  uint32_t eax, ebx, ecx, edx;
  __asm__ volatile("cpuid" : "=a"(eax) : "a"(0x80000000u), "c"(0));
  if (eax < 0x80000004u) {
    sys_str_copy(dst, cap, "x86-64");
    return;
  }

  uint32_t *out = (uint32_t *)dst;
  for (uint32_t leaf = 0x80000002u; leaf <= 0x80000004u; leaf++) {
    __asm__ volatile("cpuid"
                     : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
                     : "a"(leaf), "c"(0));
    *out++ = eax;
    *out++ = ebx;
    *out++ = ecx;
    *out++ = edx;
  }
  dst[cap - 1] = '\0';

  /* Brand strings often start with spaces; strip them. */
  uint64_t i = 0;
  while (i < cap - 1 && dst[i] == ' ') {
    i++;
  }
  if (i != 0) {
    uint64_t j = 0;
    while (i + j < cap - 1) {
      dst[j] = dst[i + j];
      j++;
    }
    dst[j] = '\0';
  }
}

/* ---- syscall_dispatch --------------------------------------------------- */

uint64_t syscall_dispatch(uint64_t num, uint64_t arg1, uint64_t arg2,
                          uint64_t arg3, uint64_t arg4) {
  (void)arg4; /* reserved for future 5-argument syscalls */
  switch (num) {
  case SYSCALL_EXIT:
    serial_write("USER: exit syscall (code ");
    serial_write_hex(arg1);
    serial_write(")\n");
    user_exit_code = arg1;
    user_exited = 1;
    g_process.exit_code = arg1;
    g_process.exited = 1;
    return SYSCALL_RESULT_EXIT;

  case SYSCALL_WRITE:
    /* The console handles backspace itself; kputchar() would draw a glyph. */
    if (arg1 == '\b') {
      console_backspace();
    } else {
      kputchar((char)arg1);
    }
    return 0;

  case SYSCALL_WRITE2: {
    /* write(buf, len): validate the user pointer by walking the *current*
     * page tables (we run on the user's CR3), then print byte by byte. */
    if (arg1 >= USER_VMA_LIMIT || arg2 > USER_VMA_LIMIT ||
        arg1 + arg2 < arg1 || arg1 + arg2 > USER_VMA_LIMIT) {
      serial_write("USER: write bad pointer\n");
      return (uint64_t)-1;
    }
    const char *buf = (const char *)arg1;
    for (uint64_t i = 0; i < arg2; i++) {
      if (!process_ensure_page((uint64_t)(buf + i), false)) {
        serial_write("USER: write unmapped page\n");
        return (uint64_t)-1;
      }
      kputchar(buf[i]);
    }
    return arg2;
  }

  case SYSCALL_OPEN: {
    /* open(path): returns a small integer fd, or -1. */
    if (user_path(arg1) != 0) {
      return (uint64_t)-1;
    }
    return (uint64_t)(int64_t)process_open(sys_path);
  }

  case SYSCALL_READ: {
    /* read(fd, buf, len): bytes read, or -1. */
    int fd = (int)arg1;
    if (fd < 0 || fd >= PROC_MAX_FDS || arg3 > SYS_SCRATCH_SIZE ||
        user_range_ok(arg2, arg3, true) != 0) {
      return (uint64_t)-1;
    }
    long n = process_read(fd, sys_scratch, arg3);
    if (n < 0) {
      return (uint64_t)-1;
    }
    if (n > 0 && copy_to_user(arg2, sys_scratch, (uint64_t)n) != 0) {
      return (uint64_t)-1;
    }
    return (uint64_t)n;
  }

  case SYSCALL_CLOSE: {
    int fd = (int)arg1;
    return (uint64_t)(int64_t)process_close(fd);
  }

  case SYSCALL_LIST: {
    /* list(index, buf, len): copy the next initrd path into buf. */
    if (arg3 == 0 || arg3 > SYS_SCRATCH_SIZE ||
        user_range_ok(arg2, arg3, true) != 0) {
      return (uint64_t)-1;
    }
    int n = process_list(arg1, (char *)sys_scratch, arg3);
    if (n < 0) {
      return (uint64_t)-1;
    }
    if (copy_to_user(arg2, sys_scratch, (uint64_t)n + 1) != 0) {
      return (uint64_t)-1;
    }
    return (uint64_t)n;
  }

  case SYSCALL_STAT: {
    /* stat(path, size_out): 0 on success, -1 otherwise. */
    uint64_t size = 0;
    if (user_path(arg1) != 0 || process_stat(sys_path, &size) != 0) {
      return (uint64_t)-1;
    }
    if (copy_to_user(arg2, &size, sizeof(size)) != 0) {
      return (uint64_t)-1;
    }
    return 0;
  }

  case SYSCALL_MPROTECT: {
    /* mprotect(addr, len, prot): addr and len must be page-aligned.  The
     * range must be in user space and currently mapped/accessible. */
    uint64_t addr = arg1, len = arg2, prot = arg3;
    if ((addr & (PAGE_SIZE - 1)) != 0 || (len & (PAGE_SIZE - 1)) != 0 ||
        len == 0 || addr >= USER_VMA_LIMIT || len > USER_VMA_LIMIT ||
        addr + len < addr || addr + len > USER_VMA_LIMIT ||
        user_range_mapped(addr, len) != 0) {
      return (uint64_t)-1;
    }

    uint64_t leaf = PTE_PRESENT;
    if ((prot & PROT_WRITE) != 0) {
      leaf |= PTE_WRITABLE;
    }
    if ((prot & PROT_EXEC) == 0 && nx_enabled()) {
      leaf |= PTE_NX;
    }
    if (prot == PROT_NONE) {
      /* No user access: clear PTE_USER so ring 3 faults on the page. */
    } else {
      leaf |= PTE_USER;
    }

    for (uint64_t v = addr; v < addr + len; v += PAGE_SIZE) {
      if (vmm_protect(v, leaf) != VMM_OK) {
        return (uint64_t)-1;
      }
    }
    process_update_vma_prot(addr, len, (int)prot);
    return 0;
  }

  case SYSCALL_GETCHAR: {
    /* Non-blocking: PS/2 queue first, then the polled serial port. */
    char c;
    if (keyboard_getchar(&c) && input_char_ok((uint8_t)c)) {
      return (uint64_t)(unsigned char)c;
    }
    serial_poll();
    if (serial_getchar(&c) && input_char_ok((uint8_t)c)) {
      return (uint64_t)(unsigned char)c;
    }
    return (uint64_t)-1;
  }

  case SYSCALL_SAVE: {
    /* save(fd, buf, len): write back into an open initrd file. */
    int fd = (int)arg1;
    if (fd < 0 || fd >= PROC_MAX_FDS || arg3 > SYS_SCRATCH_SIZE ||
        copy_from_user(sys_scratch, arg2, arg3) != 0) {
      return (uint64_t)-1;
    }
    return (uint64_t)(int64_t)process_save(fd, sys_scratch, arg3);
  }

  case SYSCALL_SYSINFO: {
    if (arg2 < SYSINFO_V1_SIZE) {
      return (uint64_t)-1;
    }
    struct cortex_sysinfo info;
    info.ticks = timer_ticks();
    info.frames_total = pmm_total_frames();
    info.frames_free = pmm_free_count();
    sys_str_copy(info.kernel, sizeof(info.kernel), "CORTEX_OS");
    sys_cpu_brand(info.cpu, sizeof(info.cpu));
    info.heap_used = kmalloc_used();
    info.heap_free = kmalloc_free_bytes();
    info.proc_pages = g_process.pages_mapped;
    info.proc_page_limit = g_process.page_limit;
    uint64_t n = arg2 < sizeof(info) ? arg2 : sizeof(info);
    if (copy_to_user(arg1, &info, n) != 0) {
      return (uint64_t)-1;
    }
    return 0;
  }

  case SYSCALL_BRK:
    return (uint64_t)process_brk(arg1);

  case SYSCALL_MMAP:
    return (uint64_t)process_mmap(arg1, arg2, arg3);

  case SYSCALL_MUNMAP:
    return (uint64_t)process_munmap(arg1, arg2);

  default:
    serial_write("USER: unknown syscall ");
    serial_write_hex(num);
    serial_write("\n");
    return (uint64_t)-1;
  }
}
