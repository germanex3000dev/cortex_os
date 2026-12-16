#include "memtest.h"
#include "console.h"
#include "pmm.h"
#include "slab.h"
#include "vmm.h"

#include <stdbool.h>
#include <stdint.h>

static void mt_puts(const char *s) {
  while (*s != '\0') {
    kputchar(*s++);
  }
}

static void mt_result(const char *name, bool ok) {
  mt_puts(ok ? "MEMTEST PASS: " : "MEMTEST FAIL: ");
  mt_puts(name);
  mt_puts("\n");
}

static void test_slab(void) {
  uint64_t base_pages = slab_pages();
  uint64_t base_use = slab_in_use();
  void *ptrs[128];
  bool ok = true;
  for (int i = 0; i < 128; i++) {
    ptrs[i] = slab_alloc(64);
    if (ptrs[i] == NULL) {
      ok = false;
    } else {
      ((uint8_t *)ptrs[i])[0] = (uint8_t)i;
    }
  }
  for (int i = 0; ok && i < 128; i++) {
    if (((uint8_t *)ptrs[i])[0] != (uint8_t)i) {
      ok = false;
    }
  }
  for (int i = 0; i < 128; i++) {
    slab_free(ptrs[i]);
  }
  if (slab_in_use() != base_use) {
    ok = false;
  }
  if (slab_pages() != base_pages) {
    ok = false;
  }
  mt_result("slab alloc/free + page reclaim", ok);
}

static void test_page_reclaim(void) {
  uint64_t before = pmm_free_count();
  uint64_t pml4 = vmm_create_address_space();
  bool ok = pml4 != 0;
  if (ok) {
    uint64_t frame = pmm_alloc_frame();
    ok = frame != 0;
    if (ok) {
      const char *msg = "reclaim";
      uint8_t *p = (uint8_t *)(vmm_get_hhdm() + frame);
      for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)msg[i];
      }
      ok = vmm_map_user_in(pml4, 0x400000, frame, PTE_WRITABLE) == VMM_OK;
      if (ok) {
        uint64_t after_map = pmm_free_count();
        ok = vmm_unmap_in(pml4, 0x400000) == VMM_OK;
        /* The PT, PD and PDPT pages created for this address must be freed. */
        ok = ok && (pmm_free_count() == after_map + 3);
        uint64_t phys, flags;
        ok = ok && vmm_translate_in(pml4, 0x400000, &phys, &flags) ==
                       VMM_ERR_NOT_MAPPED;
      }
      pmm_free_frame(frame);
    }
    vmm_destroy_address_space(pml4);
  }
  ok = ok && (pmm_free_count() == before);
  mt_result("empty page-table reclamation on unmap", ok);
}

static void test_ad_bits(void) {
  uint64_t frame = pmm_alloc_frame();
  bool ok = frame != 0;
  if (ok) {
    const uint64_t v = 0x0000700000000000ULL;
    ok = vmm_map(v, frame, PTE_WRITABLE) == VMM_OK;
    if (ok) {
      *(volatile uint64_t *)v = 0x1122334455667788ULL;
      uint64_t phys, flags;
      ok = vmm_translate(v, &phys, &flags) == VMM_OK;
      ok = ok && (flags & PTE_ACCESSED) != 0 && (flags & PTE_DIRTY) != 0;
      vmm_clear_ad(v);
      ok = ok && vmm_translate(v, &phys, &flags) == VMM_OK;
      ok = ok && (flags & (PTE_ACCESSED | PTE_DIRTY)) == 0;
      ok = ok && *(volatile uint64_t *)v == 0x1122334455667788ULL;
      ok = ok && vmm_translate(v, &phys, &flags) == VMM_OK;
      ok = ok && (flags & PTE_ACCESSED) != 0;
      vmm_clear_ad(v);
      vmm_unmap(v);
    }
    pmm_free_frame(frame);
  }
  mt_result("accessed/dirty-bit handling", ok);
}

static void test_huge_split(void) {
  uint64_t before = pmm_free_count();
  uint64_t pml4 = vmm_create_address_space();
  bool ok = pml4 != 0;
  if (ok) {
    uint64_t base = pmm_alloc_contiguous_aligned(512, PAGE_SIZE_2M);
    ok = base != 0;
    if (ok) {
      uint8_t *p = (uint8_t *)(vmm_get_hhdm() + base);
      p[0] = 0xA5;
      p[512 * 4096 - 1] = 0x5A;
      ok = vmm_map_huge_in(pml4, 0x200000, base, PTE_WRITABLE | PTE_USER,
                           PAGE_SIZE_2M) == VMM_OK;
      uint64_t phys, flags;
      if (ok) {
        ok = vmm_translate_in(pml4, 0x200000 + 0x12345, &phys, &flags) ==
                 VMM_OK &&
             (flags & PTE_HUGE) != 0 && phys == base + 0x12345;
      }
      if (ok) {
        ok = vmm_split_huge_in(pml4, 0x200000 + PAGE_SIZE) == VMM_OK;
      }
      if (ok) {
        for (uint64_t i = 0; i < 512 && ok; i++) {
          uint64_t page = 0x200000 + i * PAGE_SIZE;
          ok = vmm_translate_in(pml4, page, &phys, &flags) == VMM_OK &&
               (flags & PTE_HUGE) == 0 && phys == base + i * PAGE_SIZE;
        }
      }
      if (ok) {
        ok = vmm_clear_ad_in(pml4, 0x200000) == VMM_OK;
      }
    }
    vmm_destroy_address_space(pml4);
  }
  ok = ok && (pmm_free_count() == before);
  mt_result("2 MiB huge page map + split to 4 KiB", ok);
}

static void test_cow(void) {
  uint64_t before = pmm_free_count();
  uint64_t pml4 = vmm_create_address_space();
  bool ok = pml4 != 0;
  if (ok) {
    uint64_t frame = pmm_alloc_frame();
    ok = frame != 0;
    if (ok) {
      uint8_t *orig = (uint8_t *)(vmm_get_hhdm() + frame);
      for (int i = 0; i < 16; i++) {
        orig[i] = (uint8_t)('a' + i);
      }
      ok = vmm_map_user_in(pml4, 0x400000, frame, PTE_COW) == VMM_OK;
      if (ok) {
        ok = pmm_ref_frame(frame);
      }
      if (ok) {
        ok = vmm_map_user_in(pml4, 0x500000, frame, PTE_COW) == VMM_OK;
      }
      if (ok) {
        ok = pmm_frame_refcount(frame) == 2;
      }
      uint64_t fresh = 0;
      if (ok) {
        fresh = vmm_break_cow_in(pml4, 0x400000);
        ok = fresh != 0 && fresh != frame;
      }
      if (ok) {
        uint64_t p1, f1, p2, f2;
        ok = vmm_translate_in(pml4, 0x400000, &p1, &f1) == VMM_OK &&
             vmm_translate_in(pml4, 0x500000, &p2, &f2) == VMM_OK;
        ok = ok && p1 == fresh && p2 == frame;
        ok = ok && (f1 & PTE_WRITABLE) != 0 && (f1 & PTE_COW) == 0;
        ok = ok && (f2 & PTE_COW) != 0;
        ok = ok && pmm_frame_refcount(frame) == 1 &&
             pmm_frame_refcount(fresh) == 1;
        uint8_t *copy = (uint8_t *)(vmm_get_hhdm() + fresh);
        for (int i = 0; i < 16 && ok; i++) {
          ok = copy[i] == orig[i] && copy[i] != 0;
        }
        copy[0] = 'Z';
        ok = ok && orig[0] == 'a';
      }
    }
    vmm_destroy_address_space(pml4);
  }
  ok = ok && (pmm_free_count() == before);
  mt_result("copy-on-write break + frame refcounts", ok);
}

void memtest_run(void) {
  mt_puts("MEMTEST: start\n");
  test_slab();
  test_page_reclaim();
  test_ad_bits();
  test_huge_split();
  test_cow();
  mt_puts("MEMTEST: done\n");
}
