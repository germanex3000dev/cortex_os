/* Touches the guard page below the maximum growable stack limit.  The
 * page-fault handler must refuse to grow the stack that far and kill this
 * program instead of mapping the page. */
#include "sys.h"

#define USER_VMA_LIMIT 0x0000800000000000ULL
#define STACK_MAX_PAGES 64ULL
#define PAGE_SIZE 4096ULL

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  volatile uint8_t *guard =
      (volatile uint8_t *)(USER_VMA_LIMIT - (STACK_MAX_PAGES + 1) * PAGE_SIZE);
  sys_puts("stackguard: touching guard page (expect a fault)\n");
  *guard = 0xAA;
  sys_puts("stackguard: UNREACHABLE - guard page was mapped!\n");
  return 0;
}
