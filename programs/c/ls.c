/* User-space `ls`: enumerates the initrd with the list/stat syscalls. */
#include "sys.h"

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  char name[128];
  for (uint64_t i = 0;; i++) {
    int n = sys_list(i, name, sizeof(name));
    if (n < 0) {
      break;
    }
    uint64_t size = 0;
    if (sys_stat(name, &size) == 0) {
      sys_puts("/");
      sys_puts(name);
      sys_puts("  ");
      sys_putu64(size);
      sys_putchar('\n');
    }
  }
  return 0;
}
