#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>

/* Maximum number of simultaneously open files in a user program. */
#define PROC_MAX_FDS 8

struct initrd_file;

struct proc_fd {
  const struct initrd_file *file; /* NULL means the slot is free */
  uint64_t offset;                /* current read offset */
  char *path;                     /* heap copy of the path (for diagnostics) */
};

/* The one currently running user process.  A scheduler will replace this
 * with an array of processes later. */
struct process {
  uint64_t pml4;
  struct proc_fd fds[PROC_MAX_FDS];
  uint64_t exit_code;
  int exited;
};

extern struct process g_process;

/* Prepare the process for a new program (clears the fd table). */
void process_init(uint64_t pml4);

/* Release heap allocations owned by the process. */
void process_destroy(void);

/* File operations.  All pointers passed here are KERNEL addresses; the
 * syscall layer is responsible for validating/copying user pointers.
 * Returns fd (>= 0) or -1 on error; read returns bytes read or -1. */
int process_open(const char *path);
long process_read(int fd, uint8_t *dst, uint64_t len);
int process_save(int fd, const uint8_t *src, uint64_t len);
int process_close(int fd);

/* Enumerate initrd entries (for the `ls` syscall).  Copies the path into
 * dst and returns its length, or -1 when index is out of range. */
int process_list(uint64_t index, char *dst, uint64_t len);

/* Look up a file size.  Returns 0 on success, -1 if not found. */
int process_stat(const char *path, uint64_t *size_out);

#endif
