#ifndef PROCESS_H
#define PROCESS_H

#include <stdbool.h>
#include <stdint.h>

/* Maximum number of simultaneously open files in a user program. */
#define PROC_MAX_FDS 8

/* Per-process user page limit (16 KiB pages, 64 MiB total). */
#define PROC_PAGE_LIMIT 16384ULL

/* User address-space layout for dynamically allocated memory. */
#define USER_HEAP_BASE  0x0000000010000000ULL
#define USER_HEAP_LIMIT 0x0000000020000000ULL
#define USER_MMAP_BASE  0x0000000030000000ULL
#define USER_MMAP_LIMIT 0x0000000040000000ULL

struct initrd_file;

struct proc_fd {
  const struct initrd_file *file; /* NULL means the slot is free */
  uint64_t offset;                /* current read offset */
  char *path;                     /* heap copy of the path (for diagnostics) */
};

/* A user virtual-memory region.  Pages inside a VMA are allocated on demand
 * by the page-fault handler (or by process_ensure_page during a syscall). */
struct vma {
  uint64_t start;
  uint64_t end;
  uint64_t min_addr; /* lowest address a growdown VMA may expand to */
  int prot;          /* PROT_READ / PROT_WRITE / PROT_EXEC */
  int growdown;
  struct vma *next;
};

/* The one currently running user process.  A scheduler will replace this
 * with an array of processes later. */
struct process {
  uint64_t pml4;
  struct proc_fd fds[PROC_MAX_FDS];
  uint64_t exit_code;
  int exited;
  uint64_t pages_mapped;
  uint64_t page_limit;
  uint64_t brk;
  uint64_t mmap_next;
  struct vma *vmas;
};

extern struct process g_process;

/* Prepare the process for a new program (clears fds, VMAs and accounting). */
void process_init(uint64_t pml4);

/* Release heap/slab allocations owned by the process. */
void process_destroy(void);

/* Register the growable user stack VMA [bottom, top) that may grow down to
 * min_addr (a guard page sits just below min_addr). */
void process_setup_stack(uint64_t bottom, uint64_t top, uint64_t min_addr);

/* Page accounting. */
bool process_reserve_page(void);
void process_release_page(void);

/* Page-fault handling and demand paging.  process_handle_page_fault returns
 * true if the fault was resolved (caller returns to user mode to retry).
 * process_ensure_page validates/faults in a page for syscall buffers. */
bool process_handle_page_fault(uint64_t addr, uint64_t error);
bool process_ensure_page(uint64_t vaddr, bool for_write);

/* User virtual-memory allocator syscalls. */
long process_brk(uint64_t addr);
long process_mmap(uint64_t addr, uint64_t len, uint64_t prot);
long process_munmap(uint64_t addr, uint64_t len);
void process_update_vma_prot(uint64_t addr, uint64_t len, int prot);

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
