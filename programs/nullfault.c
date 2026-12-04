/* Test: does a plain ring-3 null dereference get isolated? */
#include "sys.h"
int main(int argc, char **argv) {
  (void)argc; (void)argv;
  sys_puts("nullfault: about to dereference address 0\n");
  *(volatile uint64_t *)0 = 0x1234;
  sys_puts("nullfault: UNREACHABLE\n");
  return 0;
}
