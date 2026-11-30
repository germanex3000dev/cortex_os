/* Example cortex_os user program: prints a greeting and its arguments. */
#include "sys.h"

int main(int argc, char **argv) {
  sys_puts("Hello from a cortex_os userspace program!\n");
  sys_puts("This ELF was loaded from the initrd by the kernel.\n");
  sys_puts("1 + 2 = ");
  sys_putu64(1 + 2);
  sys_putchar('\n');

  sys_puts("argc = ");
  sys_putu64((uint64_t)argc);
  sys_putchar('\n');
  for (int i = 0; i < argc; i++) {
    sys_puts("argv[");
    sys_putu64((uint64_t)i);
    sys_puts("] = ");
    sys_puts(argv[i]);
    sys_putchar('\n');
  }
  return 0;
}
