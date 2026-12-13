/* Demos the mprotect syscall on an unused page of the user stack. */
#include "sys.h"

#define PAGE_SIZE 4096ULL

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  uint64_t rsp;
  __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));

  /* The kernel maps 16 stack pages. Use a page below the active frames so
   * protecting it cannot break this program's own call stack. */
  uint64_t page = (rsp & ~((uint64_t)PAGE_SIZE - 1)) - PAGE_SIZE;

  sys_puts("prot: mprotect(stack page, read-only) = ");
  sys_putu64((uint64_t)(long)sys_mprotect((void *)page, PAGE_SIZE, PROT_READ));
  sys_putchar('\n');

  volatile uint8_t *p = (volatile uint8_t *)page;
  uint8_t value = *p; /* read is allowed */
  sys_puts("prot: read after protect = ");
  sys_putu64(value);
  sys_putchar('\n');

  sys_puts("prot: mprotect(stack page, rw) = ");
  sys_putu64((uint64_t)(long)sys_mprotect(
      (void *)page, PAGE_SIZE, PROT_READ | PROT_WRITE));
  sys_putchar('\n');

  *p = 0x5A; /* write is allowed again */
  sys_puts("prot: write after restore = ");
  sys_putu64(*p);
  sys_putchar('\n');

  return 0;
}
