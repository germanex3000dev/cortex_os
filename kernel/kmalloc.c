#include "kmalloc.h"
#include "pmm.h"
#include "serial.h"
#include "vmm.h"

#include <stddef.h>
#include <stdint.h>

#define KM_MAGIC 0xC0FFEE1234ABCDULL
#define KM_ALIGN 16ULL

struct km_block {
  uint64_t magic;
  uint64_t size; /* payload size in bytes */
  struct km_block *next;
  uint64_t reserved;
};

static uint64_t g_hhdm;
static uint8_t *g_cur;
static uint64_t g_left;
static struct km_block *g_free_list; /* kept sorted by address */
static uint64_t g_used;
static uint64_t g_pages; /* heap pages currently held from the PMM */

static inline uint64_t align_up(uint64_t v, uint64_t a) {
  return (v + a - 1) & ~(a - 1);
}

void kmalloc_init(uint64_t hhdm_offset) {
  g_hhdm = hhdm_offset;
  g_cur = NULL;
  g_left = 0;
  g_free_list = NULL;
  g_used = 0;
  g_pages = 0;
  serial_write("KMALLOC: heap ready (hhdm ");
  serial_write_hex(g_hhdm);
  serial_write(")\n");
}

/* Take a fresh frame from the PMM and return a pointer to its first byte
 * through the HHDM. */
static uint8_t *heap_new_page(void) {
  uint64_t phys = pmm_alloc_frame();
  if (phys == 0) {
    return NULL;
  }
  uint8_t *p = (uint8_t *)(g_hhdm + phys);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    p[i] = 0;
  }
  g_pages++;
  return p;
}

/* Insert a free block into the address-sorted list. */
static void free_list_insert(struct km_block *b) {
  struct km_block **link = &g_free_list;
  while (*link != NULL && (uintptr_t)*link < (uintptr_t)b) {
    link = &(*link)->next;
  }
  b->next = *link;
  *link = b;
}

/* Merge any adjacent free blocks.  Two blocks are adjacent when the end of
 * the first (header + payload) equals the start of the second. */
static void free_list_coalesce(void) {
  struct km_block *b = g_free_list;
  while (b != NULL && b->next != NULL) {
    uint8_t *end = (uint8_t *)b + sizeof(struct km_block) + b->size;
    if (end == (uint8_t *)b->next) {
      struct km_block *n = b->next;
      b->size += sizeof(struct km_block) + n->size;
      b->next = n->next;
    } else {
      b = b->next;
    }
  }
}

/* Return any heap page whose entire contents are on the free list. */
static void reclaim_empty_pages(void) {
  struct km_block **link = &g_free_list;
  while (*link != NULL) {
    struct km_block *b = *link;
    uintptr_t start = (uintptr_t)b;
    uintptr_t page = start & ~(PAGE_SIZE - 1);
    uintptr_t page_end = page + PAGE_SIZE;
    uintptr_t block_end = start + sizeof(struct km_block) + b->size;

    if (start == page && block_end == page_end) {
      /* Whole page free: drop the block and hand the frame back to the PMM. */
      uint64_t phys = page - g_hhdm;
      if ((uintptr_t)g_cur >= page && (uintptr_t)g_cur < page_end) {
        g_cur = NULL; /* the bump page itself was reclaimed */
        g_left = 0;
      }
      *link = b->next;
      g_pages--;
      pmm_free_frame(phys);
      continue;
    }
    link = &b->next;
  }
}

void *kmalloc(size_t size) {
  if (size == 0) {
    size = 1;
  }
  uint64_t need = align_up((uint64_t)size, KM_ALIGN);

  /* First-fit reuse of a freed block. */
  struct km_block **link = &g_free_list;
  while (*link != NULL) {
    struct km_block *b = *link;
    if (b->magic != KM_MAGIC) {
      /* Corrupt list: drop the entry. */
      *link = b->next;
      continue;
    }
    if (b->size >= need) {
      /* Split if the remainder can hold a header plus at least 16 bytes. */
      uint64_t remainder = b->size - need;
      if (remainder >= sizeof(struct km_block) + KM_ALIGN) {
        struct km_block *tail =
            (struct km_block *)((uint8_t *)b + sizeof(struct km_block) + need);
        tail->magic = KM_MAGIC;
        tail->size = remainder - sizeof(struct km_block);
        tail->next = b->next;
        *link = tail;
      } else {
        *link = b->next;
      }
      b->size = need;
      b->next = NULL;
      g_used += need + sizeof(struct km_block);
      return (uint8_t *)b + sizeof(struct km_block);
    }
    link = &b->next;
  }

  /* Bump from the current page. */
  if (g_cur == NULL || g_left < need + sizeof(struct km_block)) {
    g_cur = heap_new_page();
    if (g_cur == NULL) {
      serial_write("KMALLOC: out of memory\n");
      return NULL;
    }
    g_left = PAGE_SIZE;
  }

  struct km_block *b = (struct km_block *)g_cur;
  b->magic = KM_MAGIC;
  b->size = need;
  b->next = NULL;
  g_cur += sizeof(struct km_block) + need;
  g_left -= sizeof(struct km_block) + need;
  g_used += sizeof(struct km_block) + need;
  return (uint8_t *)b + sizeof(struct km_block);
}

void *kzalloc(size_t size) {
  void *p = kmalloc(size);
  if (p == NULL) {
    return NULL;
  }
  uint8_t *b = (uint8_t *)p;
  for (size_t i = 0; i < size; i++) {
    b[i] = 0;
  }
  return p;
}

void kfree(void *ptr) {
  if (ptr == NULL) {
    return;
  }
  struct km_block *b =
      (struct km_block *)((uint8_t *)ptr - sizeof(struct km_block));
  if (b->magic != KM_MAGIC) {
    serial_write("KMALLOC: bad free\n");
    return;
  }
  g_used -= b->size + sizeof(struct km_block);
  b->next = NULL;
  free_list_insert(b);
  free_list_coalesce();
  reclaim_empty_pages();
}

void *krealloc(void *ptr, size_t new_size) {
  if (ptr == NULL) {
    return kmalloc(new_size);
  }
  if (new_size == 0) {
    kfree(ptr);
    return NULL;
  }

  struct km_block *b =
      (struct km_block *)((uint8_t *)ptr - sizeof(struct km_block));
  if (b->magic != KM_MAGIC) {
    serial_write("KMALLOC: bad realloc\n");
    return NULL;
  }

  uint64_t need = align_up((uint64_t)new_size, KM_ALIGN);
  if (need <= b->size) {
    return ptr; /* shrinking or same size: keep the block */
  }

  void *fresh = kmalloc(new_size);
  if (fresh == NULL) {
    return NULL; /* original block is untouched */
  }

  /* Copy the old payload. b->size is the old payload size. */
  uint8_t *src = (uint8_t *)ptr;
  uint8_t *dst = (uint8_t *)fresh;
  for (uint64_t i = 0; i < b->size; i++) {
    dst[i] = src[i];
  }

  kfree(ptr);
  return fresh;
}

uint64_t kmalloc_used(void) { return g_used; }

uint64_t kmalloc_free_bytes(void) {
  uint64_t total = 0;
  for (struct km_block *b = g_free_list; b != NULL && b->magic == KM_MAGIC;
       b = b->next) {
    total += b->size;
  }
  return total + g_left;
}

uint64_t kmalloc_pages(void) { return g_pages; }
