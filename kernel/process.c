#include "initrd.h"
#include "kmalloc.h"
#include "process.h"
#include "serial.h"

#include <stddef.h>
#include <stdint.h>

struct process g_process;

void process_init(uint64_t pml4) {
  g_process.pml4 = pml4;
  g_process.exit_code = 0;
  g_process.exited = 0;
  for (uint64_t i = 0; i < PROC_MAX_FDS; i++) {
    g_process.fds[i].file = NULL;
    g_process.fds[i].offset = 0;
    g_process.fds[i].path = NULL;
  }
}

void process_destroy(void) {
  for (uint64_t i = 0; i < PROC_MAX_FDS; i++) {
    if (g_process.fds[i].path != NULL) {
      kfree(g_process.fds[i].path);
      g_process.fds[i].path = NULL;
    }
    g_process.fds[i].file = NULL;
    g_process.fds[i].offset = 0;
  }
  g_process.pml4 = 0;
}

int process_open(const char *path) {
  const struct initrd_file *f = initrd_find(path);
  if (f == NULL) {
    return -1;
  }

  int fd = -1;
  for (int i = 0; i < PROC_MAX_FDS; i++) {
    if (g_process.fds[i].file == NULL) {
      fd = i;
      break;
    }
  }
  if (fd < 0) {
    serial_write("PROC: too many open files\n");
    return -1;
  }

  /* Keep a copy of the path so the fd is independent of the caller's
   * buffer, and so kfree() has a well-defined owner. */
  uint64_t len = 0;
  while (path[len] != '\0' && len < 256) {
    len++;
  }
  char *copy = kzalloc(len + 1);
  if (copy == NULL) {
    return -1;
  }
  for (uint64_t i = 0; i < len; i++) {
    copy[i] = path[i];
  }

  g_process.fds[fd].file = f;
  g_process.fds[fd].offset = 0;
  g_process.fds[fd].path = copy;
  return fd;
}

long process_read(int fd, uint8_t *dst, uint64_t len) {
  if (fd < 0 || fd >= PROC_MAX_FDS) {
    return -1;
  }
  struct proc_fd *pfd = &g_process.fds[fd];
  if (pfd->file == NULL) {
    return -1;
  }

  uint64_t pos = pfd->offset;
  if (pos >= pfd->file->size) {
    return 0; /* EOF */
  }
  uint64_t remaining = pfd->file->size - pos;
  if (len > remaining) {
    len = remaining;
  }
  for (uint64_t i = 0; i < len; i++) {
    dst[i] = pfd->file->data[pos + i];
  }
  pfd->offset += len;
  return (long)len;
}

/* Overwrite an open initrd file in place. The caller has already copied the
 * user buffer into kernel memory. */
int process_save(int fd, const uint8_t *src, uint64_t len) {
  if (fd < 0 || fd >= PROC_MAX_FDS) {
    return -1;
  }
  struct proc_fd *pfd = &g_process.fds[fd];
  if (pfd->file == NULL) {
    return -1;
  }
  return initrd_write(pfd->path, src, len);
}

int process_close(int fd) {
  if (fd < 0 || fd >= PROC_MAX_FDS || g_process.fds[fd].file == NULL) {
    return -1;
  }
  if (g_process.fds[fd].path != NULL) {
    kfree(g_process.fds[fd].path);
  }
  g_process.fds[fd].path = NULL;
  g_process.fds[fd].file = NULL;
  g_process.fds[fd].offset = 0;
  return 0;
}

int process_list(uint64_t index, char *dst, uint64_t len) {
  if (index >= initrd_count()) {
    return -1;
  }
  const struct initrd_file *f = initrd_at(index);
  uint64_t n = 0;
  while (f->path[n] != '\0' && n < 256) {
    n++;
  }
  if (len == 0) {
    return (int)n;
  }
  uint64_t copy = n < len - 1 ? n : len - 1;
  for (uint64_t i = 0; i < copy; i++) {
    dst[i] = f->path[i];
  }
  dst[copy] = '\0';
  return (int)copy;
}

int process_stat(const char *path, uint64_t *size_out) {
  const struct initrd_file *f = initrd_find(path);
  if (f == NULL) {
    return -1;
  }
  *size_out = f->size;
  return 0;
}
