/* User-space `cat`: opens files from the initrd using the new file syscalls.
 * Usage: cat <path> [path ...] */
#include "sys.h"

static void print_file(const char *path) {
  int fd = sys_open(path);
  if (fd < 0) {
    sys_puts("cat: cannot open ");
    sys_puts(path);
    sys_putchar('\n');
    return;
  }

  char buf[256];
  for (;;) {
    long n = sys_read(fd, buf, sizeof(buf));
    if (n < 0) {
      sys_puts("cat: read error\n");
      break;
    }
    if (n == 0) {
      break;
    }
    sys_write(buf, (uint64_t)n);
  }
  sys_close(fd);
}

int main(int argc, char **argv) {
  if (argc < 2) {
    sys_puts("usage: cat <path> [path ...]\n");
    return 1;
  }
  for (int i = 1; i < argc; i++) {
    print_file(argv[i]);
  }
  return 0;
}
