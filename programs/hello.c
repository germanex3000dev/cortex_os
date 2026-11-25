/* Example cortex_os user program: prints a greeting and exits. */
#include "sys.h"

int main(void) {
  sys_puts("Hello from a cortex_os userspace program!\n");
  sys_puts("This ELF was loaded from the initrd by the kernel.\n");
  sys_puts("1 + 2 = ");
  sys_putu64(1 + 2);
  sys_putchar('\n');
  return 0;
}
