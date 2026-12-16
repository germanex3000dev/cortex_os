/* Exercises the user virtual-memory allocator and demand paging:
 * brk() heap growth/shrink, anonymous mmap()/munmap(), mprotect() on an
 * mmap page, stack growth beyond the initial eagerly mapped pages, and the
 * per-process memory accounting exposed by sysinfo(). */
#include "sys.h"

#define PAGE_SIZE 4096ULL

static int fail(const char *what) {
  sys_puts("mem: FAIL: ");
  sys_puts(what);
  sys_puts("\n");
  return 1;
}

/* Touching this many pages forces the growable stack VMA to fault in fresh
 * pages below the 16 initially mapped stack pages. */
static uint32_t touch_big_stack(void) {
  volatile uint8_t buf[96 * 1024];
  for (uint64_t i = 0; i < sizeof(buf); i += PAGE_SIZE) {
    buf[i] = (uint8_t)(i / PAGE_SIZE + 1);
  }
  uint32_t sum = 0;
  for (uint64_t i = 0; i < sizeof(buf); i += PAGE_SIZE) {
    sum += buf[i];
  }
  return sum;
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  struct cortex_sysinfo info;
  if (sys_sysinfo(&info) != 0) {
    return fail("sysinfo");
  }
  if (info.proc_page_limit == 0 || info.proc_pages == 0) {
    return fail("initial page accounting");
  }

  /* brk: grow by three pages, touch them, then shrink back. */
  uint64_t heap0 = (uint64_t)sys_brk(0);
  uint64_t heap1 = (uint64_t)sys_brk(heap0 + 3 * PAGE_SIZE);
  if (heap1 != heap0 + 3 * PAGE_SIZE) {
    return fail("brk grow");
  }
  volatile uint8_t *h = (volatile uint8_t *)heap0;
  for (uint64_t p = 0; p < 3; p++) {
    h[p * PAGE_SIZE] = (uint8_t)(0x40 + p);
  }
  struct cortex_sysinfo after_brk;
  if (sys_sysinfo(&after_brk) != 0 ||
      after_brk.proc_pages != info.proc_pages + 3) {
    return fail("brk page accounting");
  }
  if (sys_brk(heap0) != (long)heap0) {
    return fail("brk shrink");
  }
  struct cortex_sysinfo after_shrink;
  if (sys_sysinfo(&after_shrink) != 0 ||
      after_shrink.proc_pages != info.proc_pages) {
    return fail("brk shrink accounting");
  }

  /* mmap: four anonymous pages, demand-faulted and zero-filled. */
  long map = sys_mmap(0, 4 * PAGE_SIZE, PROT_READ | PROT_WRITE);
  if (map <= 0) {
    return fail("mmap");
  }
  volatile uint8_t *m = (volatile uint8_t *)map;
  for (uint64_t p = 0; p < 4; p++) {
    if (m[p * PAGE_SIZE] != 0) {
      return fail("mmap not zero-filled");
    }
    m[p * PAGE_SIZE] = (uint8_t)(0x10 + p);
  }
  struct cortex_sysinfo after_mmap;
  if (sys_sysinfo(&after_mmap) != 0 ||
      after_mmap.proc_pages != info.proc_pages + 4) {
    return fail("mmap page accounting");
  }

  /* mprotect the first mapped page read-only and read it back. */
  if (sys_mprotect((void *)map, PAGE_SIZE, PROT_READ) != 0) {
    return fail("mprotect read-only");
  }
  if (m[0] != 0x10) {
    return fail("mprotect read");
  }
  if (sys_mprotect((void *)map, PAGE_SIZE, PROT_READ | PROT_WRITE) != 0) {
    return fail("mprotect restore");
  }

  /* munmap all four pages and confirm the accounting dropped again. */
  if (sys_munmap((uint64_t)map, 4 * PAGE_SIZE) != 0) {
    return fail("munmap");
  }
  struct cortex_sysinfo after_munmap;
  if (sys_sysinfo(&after_munmap) != 0 ||
      after_munmap.proc_pages != info.proc_pages) {
    return fail("munmap accounting");
  }

  /* Stack growth: touch a 96 KiB local array that extends below the
   * initially mapped stack pages. */
  struct cortex_sysinfo before_stack;
  if (sys_sysinfo(&before_stack) != 0) {
    return fail("sysinfo before stack");
  }
  uint32_t sum = touch_big_stack();
  struct cortex_sysinfo after_stack;
  if (sys_sysinfo(&after_stack) != 0 ||
      after_stack.proc_pages <= before_stack.proc_pages) {
    return fail("stack growth");
  }
  if (sum == 0) {
    return fail("stack contents");
  }

  /* Kernel heap statistics are exposed through sysinfo too. */
  if (after_stack.heap_free == 0) {
    return fail("heap statistics");
  }

  sys_puts("mem: PASS brk/mmap/munmap/mprotect/stack-growth/accounting\n");
  return 0;
}
