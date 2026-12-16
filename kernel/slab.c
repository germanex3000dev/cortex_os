#include "slab.h"
#include "pmm.h"
#include "serial.h"
#include "vmm.h"

#define SLAB_MAGIC 0x534C4142u /* "SLAB" */
#define SLAB_MAX_CLASSES 8

static const size_t slab_sizes[SLAB_MAX_CLASSES] = {16,   32,   64,    128,
                                                    256,  512,  1024,  2048};

struct slab_page {
  uint32_t magic;
  uint16_t cache_idx;
  uint16_t in_use;
  uint32_t capacity;
  uint32_t reserved;
  struct slab_page *next;
  struct slab_page *prev;
};

struct slab_cache {
  size_t obj_size;
  void *free_list;
  struct slab_page *pages;
  uint64_t in_use;
  uint64_t total_objects;
};

static struct slab_cache g_caches[SLAB_MAX_CLASSES];
static uint64_t g_hhdm;
static uint64_t g_pages;
static uint64_t g_in_use;

static inline uint64_t slab_header_size(void) {
  uint64_t sz = sizeof(struct slab_page);
  return (sz + 15) & ~15ULL;
}

void slab_init(uint64_t hhdm_offset) {
  g_hhdm = hhdm_offset;
  g_pages = 0;
  g_in_use = 0;
  for (int i = 0; i < SLAB_MAX_CLASSES; i++) {
    g_caches[i].obj_size = slab_sizes[i];
    g_caches[i].free_list = NULL;
    g_caches[i].pages = NULL;
    g_caches[i].in_use = 0;
    g_caches[i].total_objects = 0;
  }
  serial_write("SLAB: allocator ready\n");
}

static int slab_class_for(size_t size) {
  for (int i = 0; i < SLAB_MAX_CLASSES; i++) {
    if (size <= slab_sizes[i]) {
      return i;
    }
  }
  return -1;
}

static struct slab_page *slab_add_page(int idx) {
  struct slab_cache *c = &g_caches[idx];
  uint64_t phys = pmm_alloc_frame();
  if (phys == 0) {
    return NULL;
  }
  uint8_t *base = (uint8_t *)(g_hhdm + phys);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    base[i] = 0;
  }

  struct slab_page *hdr = (struct slab_page *)base;
  uint64_t hdr_sz = slab_header_size();
  uint32_t cap = (uint32_t)((PAGE_SIZE - hdr_sz) / c->obj_size);
  if (cap == 0) {
    pmm_free_frame(phys);
    return NULL;
  }

  hdr->magic = SLAB_MAGIC;
  hdr->cache_idx = (uint16_t)idx;
  hdr->in_use = 0;
  hdr->capacity = cap;
  hdr->reserved = 0;
  hdr->prev = NULL;
  hdr->next = c->pages;
  if (c->pages != NULL) {
    c->pages->prev = hdr;
  }
  c->pages = hdr;

  for (uint32_t i = 0; i < cap; i++) {
    void *obj = base + hdr_sz + (uint64_t)i * c->obj_size;
    *(void **)obj = c->free_list;
    c->free_list = obj;
  }
  c->total_objects += cap;
  g_pages++;
  return hdr;
}

void *slab_alloc(size_t size) {
  if (g_hhdm == 0) {
    return NULL;
  }
  if (size == 0) {
    size = 1;
  }
  int idx = slab_class_for(size);
  if (idx < 0) {
    serial_write("SLAB: object too large\n");
    return NULL;
  }
  struct slab_cache *c = &g_caches[idx];
  if (c->free_list == NULL) {
    if (slab_add_page(idx) == NULL) {
      return NULL;
    }
  }

  void *obj = c->free_list;
  c->free_list = *(void **)obj;
  struct slab_page *hdr =
      (struct slab_page *)((uintptr_t)obj & ~(uintptr_t)(PAGE_SIZE - 1));
  hdr->in_use++;
  c->in_use++;
  g_in_use++;

  uint8_t *p = (uint8_t *)obj;
  for (size_t i = 0; i < c->obj_size; i++) {
    p[i] = 0;
  }
  return obj;
}

void slab_free(void *ptr) {
  if (ptr == NULL) {
    return;
  }
  uintptr_t addr = (uintptr_t)ptr;
  uintptr_t base = addr & ~(uintptr_t)(PAGE_SIZE - 1);
  struct slab_page *hdr = (struct slab_page *)base;
  if (hdr->magic != SLAB_MAGIC || hdr->cache_idx >= SLAB_MAX_CLASSES) {
    serial_write("SLAB: bad free\n");
    return;
  }
  int idx = hdr->cache_idx;
  struct slab_cache *c = &g_caches[idx];

  uint64_t off = addr - base;
  if (off < slab_header_size() || (off - slab_header_size()) % c->obj_size != 0) {
    serial_write("SLAB: free of non-object pointer\n");
    return;
  }

  *(void **)ptr = c->free_list;
  c->free_list = ptr;
  if (hdr->in_use > 0) {
    hdr->in_use--;
  }
  if (c->in_use > 0) {
    c->in_use--;
  }
  if (g_in_use > 0) {
    g_in_use--;
  }

  if (hdr->in_use == 0) {
    /* Remove every free object belonging to this page from the cache list. */
    void **link = &c->free_list;
    while (*link != NULL) {
      uintptr_t a = (uintptr_t)*link;
      if (a >= base && a < base + PAGE_SIZE) {
        *link = *(void **)(*link);
      } else {
        link = (void **)(*link);
      }
    }
    /* Unlink the page header from the cache's page list. */
    if (hdr->prev != NULL) {
      hdr->prev->next = hdr->next;
    } else {
      c->pages = hdr->next;
    }
    if (hdr->next != NULL) {
      hdr->next->prev = hdr->prev;
    }
    c->total_objects -= hdr->capacity;
    uint64_t phys = base - g_hhdm;
    hdr->magic = 0;
    g_pages--;
    pmm_free_frame(phys);
  }
}

uint64_t slab_pages(void) { return g_pages; }

uint64_t slab_in_use(void) { return g_in_use; }

uint64_t slab_total_objects(void) {
  uint64_t total = 0;
  for (int i = 0; i < SLAB_MAX_CLASSES; i++) {
    total += g_caches[i].total_objects;
  }
  return total;
}
