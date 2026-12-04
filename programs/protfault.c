/* Demonstrates that mprotect is enforced: a write to a read-only page
 * faults from ring 3, and the kernel kills this program instead of halting. */
#include "sys.h"

#define PAGE_SIZE 4096ULL

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  uint64_t rsp;
  __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));
  uint64_t page = (rsp & ~((uint64_t)PAGE_SIZE - 1)) - PAGE_SIZE;

  sys_puts("protfault: making page read-only...\n");
  if (sys_mprotect((void *)page, PAGE_SIZE, PROT_READ) != 0) {
    sys_puts("protfault: mprotect failed\n");
    return 1;
  }
  sys_puts("protfault: writing to a read-only page now (expect a fault)\n");

  *(volatile uint8_t *)page = 0xFF; /* should fault: killed by kernel */

  sys_puts("protfault: UNREACHABLE - protection is not enforced!\n");
  return 0;
}
