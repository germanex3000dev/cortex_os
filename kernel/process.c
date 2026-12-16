#include "initrd.h"
#include "kmalloc.h"
#include "pmm.h"
#include "process.h"
#include "serial.h"
#include "slab.h"
#include "syscall.h"
#include "vmm.h"

#include <stddef.h>
#include <stdint.h>

struct process g_process;

static uint64_t proc_rdmsr(uint32_t msr) {
  uint32_t low;
  uint32_t high;
  __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
  return ((uint64_t)high << 32) | low;
}

static bool proc_nx_enabled(void) {
  return (proc_rdmsr(0xC0000080u) & (1ULL << 11)) != 0;
}

static uint64_t prot_to_pte(int prot) {
  uint64_t f = PTE_USER;
  if ((prot & PROT_WRITE) != 0) {
    f |= PTE_WRITABLE;
  }
  if ((prot & PROT_EXEC) == 0 && proc_nx_enabled()) {
    f |= PTE_NX;
  }
  return f;
}

static uint64_t align_down_page(uint64_t v) { return v & ~(PAGE_SIZE - 1); }

static uint64_t align_up_page(uint64_t v) {
  return (v + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
}

/* ---- VMA helpers ------------------------------------------------------- */

static int vma_add(uint64_t start, uint64_t end, uint64_t min_addr, int prot,
                   int growdown) {
  struct vma *v = slab_alloc(sizeof(struct vma));
  if (v == NULL) {
    return -1;
  }
  v->start = start;
  v->end = end;
  v->min_addr = min_addr;
  v->prot = prot;
  v->growdown = growdown;
  v->next = g_process.vmas;
  g_process.vmas = v;
  return 0;
}

static struct vma *process_find_vma(uint64_t page) {
  for (struct vma *v = g_process.vmas; v != NULL; v = v->next) {
    if (v->growdown) {
      if (page >= v->min_addr && page < v->end) {
        return v;
      }
    } else if (page >= v->start && page < v->end) {
      return v;
    }
  }
  return NULL;
}

static bool range_overlaps(uint64_t start, uint64_t end) {
  for (struct vma *v = g_process.vmas; v != NULL; v = v->next) {
    uint64_t vs = v->growdown ? v->min_addr : v->start;
    uint64_t ve = v->end;
    if (!(end <= vs || start >= ve)) {
      return true;
    }
  }
  return false;
}

static uint64_t find_mmap_region(uint64_t span) {
  uint64_t start = align_up_page(g_process.mmap_next);
  if (start < USER_MMAP_BASE) {
    start = USER_MMAP_BASE;
  }
  for (;;) {
    if (start + span < start || start + span > USER_MMAP_LIMIT) {
      return 0;
    }
    uint64_t bump = 0;
    for (struct vma *v = g_process.vmas; v != NULL; v = v->next) {
      uint64_t vs = v->growdown ? v->min_addr : v->start;
      uint64_t ve = v->end;
      if (!(start + span <= vs || start >= ve)) {
        if (ve > bump) {
          bump = ve;
        }
      }
    }
    if (bump == 0) {
      return start;
    }
    start = align_up_page(bump);
  }
}

/* ---- Process lifecycle ------------------------------------------------- */

void process_init(uint64_t pml4) {
  g_process.pml4 = pml4;
  g_process.exit_code = 0;
  g_process.exited = 0;
  g_process.pages_mapped = 0;
  g_process.page_limit = PROC_PAGE_LIMIT;
  g_process.brk = USER_HEAP_BASE;
  g_process.mmap_next = USER_MMAP_BASE;
  g_process.vmas = NULL;
  for (uint64_t i = 0; i < PROC_MAX_FDS; i++) {
    g_process.fds[i].file = NULL;
    g_process.fds[i].offset = 0;
    g_process.fds[i].path = NULL;
  }
  vma_add(USER_HEAP_BASE, USER_HEAP_BASE, 0, PROT_READ | PROT_WRITE, 0);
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
  while (g_process.vmas != NULL) {
    struct vma *v = g_process.vmas;
    g_process.vmas = v->next;
    slab_free(v);
  }
  g_process.pml4 = 0;
  g_process.pages_mapped = 0;
}

void process_setup_stack(uint64_t bottom, uint64_t top, uint64_t min_addr) {
  vma_add(bottom, top, min_addr, PROT_READ | PROT_WRITE, 1);
}

bool process_reserve_page(void) {
  if (g_process.pages_mapped >= g_process.page_limit) {
    return false;
  }
  g_process.pages_mapped++;
  return true;
}

void process_release_page(void) {
  if (g_process.pages_mapped > 0) {
    g_process.pages_mapped--;
  }
}

/* ---- Demand paging ----------------------------------------------------- */

static bool process_demand_map(uint64_t page, bool for_write) {
  page = align_down_page(page);
  struct vma *v = process_find_vma(page);
  if (v == NULL) {
    return false;
  }
  if (for_write && (v->prot & PROT_WRITE) == 0) {
    return false;
  }
  if (!for_write && (v->prot & (PROT_READ | PROT_EXEC)) == 0) {
    return false;
  }
  if (g_process.pages_mapped >= g_process.page_limit) {
    serial_write("PROC: page limit reached\n");
    return false;
  }

  uint64_t frame = pmm_alloc_frame();
  if (frame == 0) {
    return false;
  }
  uint8_t *p = (uint8_t *)(vmm_get_hhdm() + frame);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    p[i] = 0;
  }
  if (vmm_map_user_in(g_process.pml4, page, frame, prot_to_pte(v->prot)) !=
      VMM_OK) {
    pmm_free_frame(frame);
    return false;
  }
  if (v->growdown && page < v->start) {
    v->start = page;
  }
  process_reserve_page();
  return true;
}

bool process_handle_page_fault(uint64_t addr, uint64_t error) {
  if ((error & 4) == 0) {
    return false; /* kernel fault: never handled */
  }
  uint64_t page = align_down_page(addr);
  bool present = (error & 1) != 0;
  bool write = (error & 2) != 0;
  bool fetch = (error & 16) != 0;

  if (present) {
    uint64_t phys, flags;
    if (vmm_translate_in(g_process.pml4, page, &phys, &flags) != VMM_OK) {
      return false;
    }
    if (write && (flags & PTE_COW) != 0 && (flags & PTE_USER) != 0) {
      return vmm_break_cow_in(g_process.pml4, page) != 0;
    }
    return false;
  }

  struct vma *v = process_find_vma(page);
  if (v == NULL) {
    return false;
  }
  if (write && (v->prot & PROT_WRITE) == 0) {
    return false;
  }
  if (fetch && (v->prot & PROT_EXEC) == 0) {
    return false;
  }
  if (!write && !fetch && (v->prot & PROT_READ) == 0) {
    return false;
  }
  return process_demand_map(page, write);
}

bool process_ensure_page(uint64_t vaddr, bool for_write) {
  uint64_t page = align_down_page(vaddr);
  uint64_t phys, flags;
  if (vmm_translate_in(g_process.pml4, page, &phys, &flags) == VMM_OK) {
    if ((flags & PTE_USER) == 0) {
      return false;
    }
    if (for_write) {
      if ((flags & PTE_COW) != 0) {
        if (vmm_break_cow_in(g_process.pml4, page) == 0) {
          return false;
        }
      } else if ((flags & PTE_WRITABLE) == 0) {
        return false;
      }
    }
    return true;
  }
  return process_demand_map(page, for_write);
}

/* Free every present page in [start, end) and release its frame. */
static void unmap_user_range(uint64_t start, uint64_t end) {
  for (uint64_t page = start; page < end; page += PAGE_SIZE) {
    uint64_t phys, flags;
    if (vmm_translate_in(g_process.pml4, page, &phys, &flags) == VMM_OK) {
      pmm_free_frame(phys & PTE_ADDR_MASK);
      vmm_unmap_in(g_process.pml4, page);
      process_release_page();
    }
  }
}

/* ---- brk / mmap / munmap ----------------------------------------------- */

long process_brk(uint64_t addr) {
  if (addr == 0) {
    return (long)g_process.brk;
  }
  if (addr < USER_HEAP_BASE || addr > USER_HEAP_LIMIT) {
    return -1;
  }
  uint64_t old_end = align_up_page(g_process.brk);
  uint64_t new_end = align_up_page(addr);
  if (new_end > USER_HEAP_LIMIT) {
    return -1;
  }
  if (new_end < old_end) {
    unmap_user_range(new_end, old_end);
  }

  struct vma *heap = NULL;
  for (struct vma *v = g_process.vmas; v != NULL; v = v->next) {
    if (!v->growdown && v->start == USER_HEAP_BASE) {
      heap = v;
      break;
    }
  }
  if (heap == NULL) {
    if (vma_add(USER_HEAP_BASE, new_end, 0, PROT_READ | PROT_WRITE, 0) != 0) {
      return -1;
    }
  } else {
    heap->end = new_end;
  }
  g_process.brk = addr;
  return (long)addr;
}

long process_mmap(uint64_t addr, uint64_t len, uint64_t prot) {
  if (len == 0) {
    return -1;
  }
  if ((prot & ~(uint64_t)(PROT_READ | PROT_WRITE | PROT_EXEC)) != 0) {
    return -1;
  }
  uint64_t span = align_up_page(len);
  if (span == 0 || span < len) {
    return -1;
  }

  uint64_t start;
  if (addr == 0) {
    start = find_mmap_region(span);
    if (start == 0) {
      return -1;
    }
    g_process.mmap_next = start + span;
  } else {
    if ((addr & (PAGE_SIZE - 1)) != 0) {
      return -1;
    }
    if (addr < USER_MMAP_BASE || addr + span < addr ||
        addr + span > USER_MMAP_LIMIT) {
      return -1;
    }
    if (range_overlaps(addr, addr + span)) {
      return -1;
    }
    start = addr;
  }

  if (vma_add(start, start + span, 0, (int)prot, 0) != 0) {
    return -1;
  }
  return (long)start;
}

long process_munmap(uint64_t addr, uint64_t len) {
  if (len == 0 || (addr & (PAGE_SIZE - 1)) != 0) {
    return -1;
  }
  uint64_t span = align_up_page(len);
  if (span == 0 || span < len || addr < USER_MMAP_BASE ||
      addr + span < addr || addr + span > USER_MMAP_LIMIT) {
    return -1;
  }
  uint64_t end = addr + span;

  bool any = false;
  struct vma **link = &g_process.vmas;
  while (*link != NULL) {
    struct vma *v = *link;
    if (v->growdown || end <= v->start || addr >= v->end) {
      link = &v->next;
      continue;
    }
    any = true;
    if (addr <= v->start && end >= v->end) {
      *link = v->next;
      slab_free(v);
      continue;
    }
    if (addr <= v->start && end < v->end) {
      v->start = end;
      link = &v->next;
      continue;
    }
    if (addr > v->start && end >= v->end) {
      v->end = addr;
      link = &v->next;
      continue;
    }
    /* Split the VMA around the unmapped middle. */
    struct vma *nv = slab_alloc(sizeof(struct vma));
    if (nv == NULL) {
      return -1;
    }
    uint64_t old_end = v->end;
    v->end = addr;
    nv->start = end;
    nv->end = old_end;
    nv->min_addr = 0;
    nv->prot = v->prot;
    nv->growdown = 0;
    nv->next = v->next;
    v->next = nv;
    link = &nv->next;
  }
  if (!any) {
    return -1;
  }
  unmap_user_range(addr, end);
  return 0;
}

void process_update_vma_prot(uint64_t addr, uint64_t len, int prot) {
  if (len == 0) {
    return;
  }
  uint64_t end = addr + len;
  if (end < addr) {
    return;
  }
  for (struct vma *v = g_process.vmas; v != NULL; v = v->next) {
    if (!v->growdown && v->start >= addr && v->end <= end) {
      v->prot = prot;
    }
  }
}

/* ---- File operations --------------------------------------------------- */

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
