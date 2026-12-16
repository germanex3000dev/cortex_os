/* cortex_os user-space syscall ABI.
 *
 * Syscalls use the `syscall` instruction:
 *   RAX = syscall number, RDI/RSI/RDX/R10 = arguments, RCX/R11 clobbered.
 *
 * RAX must be declared as an OUTPUT constraint so the compiler knows the
 * syscall overwrites it (otherwise it may only set it once before a loop). */
#ifndef USER_SYS_H
#define USER_SYS_H

#include <stdint.h>

#define SYS_EXIT    0  /* void sys_exit(uint64_t code)                    */
#define SYS_PUTCHAR 1  /* void sys_putchar(char c)                         */
#define SYS_WRITE   2  /* long sys_write(const char *buf, uint64_t len)    */
#define SYS_OPEN    3  /* int sys_open(const char *path)                   */
#define SYS_READ    4  /* long sys_read(int fd, void *buf, uint64_t len)   */
#define SYS_CLOSE   5  /* int sys_close(int fd)                            */
#define SYS_LIST    6  /* int sys_list(uint64_t i, char *buf, uint64_t len)*/
#define SYS_STAT    7  /* int sys_stat(const char *path, uint64_t *size)   */
#define SYS_MPROTECT 8 /* int sys_mprotect(void *addr, uint64_t len, int prot) */
#define SYS_GETCHAR 9  /* long sys_getchar(void)                            */
#define SYS_SAVE    10 /* int sys_save(int fd, const void *buf, uint64_t len)       */
#define SYS_SYSINFO 11 /* int sys_sysinfo(struct cortex_sysinfo *info)               */
#define SYS_BRK     12 /* long sys_brk(uint64_t addr)                                */
#define SYS_MMAP    13 /* long sys_mmap(uint64_t addr, uint64_t len, uint64_t prot)  */
#define SYS_MUNMAP  14 /* long sys_munmap(uint64_t addr, uint64_t len)               */

/* Fixed layout shared with kernel/syscall.h (also usable from assembly). */
#define SYSINFO_KERNEL_LEN 32
#define SYSINFO_CPU_LEN    48
struct cortex_sysinfo {
  uint64_t ticks;
  uint64_t frames_total;
  uint64_t frames_free;
  char kernel[SYSINFO_KERNEL_LEN];
  char cpu[SYSINFO_CPU_LEN];
  uint64_t heap_used;
  uint64_t heap_free;
  uint64_t proc_pages;
  uint64_t proc_page_limit;
};

/* Protection flags for sys_mprotect. */
#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

static inline void sys_exit(uint64_t code) {
  __asm__ volatile("syscall"
                   :
                   : "a"((uint64_t)SYS_EXIT), "D"(code)
                   : "rcx", "r11", "memory");
  __builtin_unreachable();
}

static inline void sys_putchar(char c) {
  uint64_t ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_PUTCHAR),
                     "D"((uint64_t)(unsigned char)c), "S"((uint64_t)0)
                   : "rcx", "r11", "memory");
}

static inline long sys_write(const char *buf, uint64_t len) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_WRITE), "D"(buf), "S"(len)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline int sys_open(const char *path) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_OPEN), "D"(path)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

static inline long sys_read(int fd, void *buf, uint64_t len) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_READ), "D"((long)fd), "S"(buf), "d"(len)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline int sys_close(int fd) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_CLOSE), "D"((long)fd)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

static inline int sys_list(uint64_t index, char *buf, uint64_t len) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_LIST), "D"(index), "S"(buf), "d"(len)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

static inline int sys_stat(const char *path, uint64_t *size_out) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_STAT), "D"(path), "S"(size_out)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

static inline int sys_mprotect(void *addr, uint64_t len, int prot) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_MPROTECT), "D"(addr), "S"(len),
                     "d"((uint64_t)(long)prot)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

/* Non-blocking input: returns the next character, or -1 if none is waiting. */
static inline long sys_getchar(void) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_GETCHAR)
                   : "rcx", "r11", "memory");
  return ret;
}

/* Save up to 512 bytes back into an open initrd file (in-memory only). */
static inline int sys_save(int fd, const void *buf, uint64_t len) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_SAVE), "D"((long)fd), "S"(buf), "d"(len)
                   : "rcx", "r11", "memory");
  return (int)ret;
}

static inline int sys_sysinfo(struct cortex_sysinfo *info) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_SYSINFO), "D"(info), "S"(sizeof(*info))
                   : "rcx", "r11", "memory");
  return (int)ret;
}

/* Program break (heap) allocator.  sys_brk(0) returns the current break;
 * sys_brk(new) sets it and returns the new break, or -1 on failure. */
static inline long sys_brk(uint64_t addr) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_BRK), "D"(addr)
                   : "rcx", "r11", "memory");
  return ret;
}

/* Anonymous private mapping; addr==0 lets the kernel choose. */
static inline long sys_mmap(uint64_t addr, uint64_t len, uint64_t prot) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_MMAP), "D"(addr), "S"(len), "d"(prot)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline long sys_munmap(uint64_t addr, uint64_t len) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"((uint64_t)SYS_MUNMAP), "D"(addr), "S"(len)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline uint64_t sys_strlen(const char *s) {
  uint64_t n = 0;
  while (s[n]) n++;
  return n;
}

static inline void sys_puts(const char *s) { sys_write(s, sys_strlen(s)); }

/* Helper: write an unsigned 64-bit value in decimal. */
static inline void sys_putu64(uint64_t value) {
  char buf[21];
  int i = 20;
  buf[i] = '\0';
  if (value == 0) {
    buf[--i] = '0';
  } else {
    while (value) {
      buf[--i] = (char)('0' + (value % 10));
      value /= 10;
    }
  }
  sys_write(&buf[i], 20 - i);
}

#endif
