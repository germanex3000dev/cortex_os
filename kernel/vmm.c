#include "vmm.h"
#include "limine.h"
#include "pmm.h"
#include "serial.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TABLE_ENTRIES 512ULL

static uint64_t hhdm;

static inline uint64_t read_cr3(void) {
  uint64_t value;
  __asm__ volatile("mov %%cr3, %0" : "=r"(value));
  return value;
}

static inline void invlpg(uint64_t virt) {
  __asm__ volatile("invlpg (%0)" : : "r"(virt) : "memory");
}

/* Flush the whole TLB by reloading CR3 (used after splitting huge pages). */
static inline void flush_tlb_all(void) {
  uint64_t cr3 = read_cr3();
  __asm__ volatile("mov %0, %%cr3" : : "r"(cr3) : "memory");
}

static uint64_t rdmsr(uint32_t msr) {
  uint32_t low;
  uint32_t high;
  __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
  return ((uint64_t)high << 32) | low;
}

static uint64_t align_down(uint64_t v, uint64_t a) {
  return v & ~(a - 1);
}

static uint64_t align_up(uint64_t v, uint64_t a) {
  return (v + a - 1) & ~(a - 1);
}

/* Allocate one frame and zero it through the HHDM. The caller must have
 * initialized the PMM and set the HHDM offset first. Returns the physical
 * address of the new page-table page, or 0 on failure. */
static uint64_t alloc_zeroed_table(void) {
  uint64_t phys = pmm_alloc_frame();
  if (phys == 0) {
    return 0;
  }

  uint64_t *table = (uint64_t *)(hhdm + phys);
  for (uint64_t i = 0; i < TABLE_ENTRIES; i++) {
    table[i] = 0;
  }

  return phys;
}

void vmm_init(uint64_t hhdm_offset) { hhdm = hhdm_offset; }

uint64_t vmm_create_pml4(void) {
  uint64_t phys = alloc_zeroed_table();
  return phys; /* 0 if the PMM is out of frames */
}

/* ---- Core walkers that target an arbitrary PML4 (physical address) ----- */

static const uint32_t shifts[4] = {39, 30, 21, 12};

int vmm_map_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  if ((virt & (PAGE_SIZE - 1)) != 0 || (phys & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  if ((phys & ~PTE_ADDR_MASK) != 0) {
    return VMM_ERR_INVALID;
  }

  if ((flags & PTE_HUGE) != 0) {
    /* We only ever build 4 KiB mappings. */
    return VMM_ERR_HUGE;
  }

  /* Only PRESENT, WRITABLE, USER, NX and the software COW bit are valid. */
  if ((flags & ~(PTE_PRESENT | PTE_WRITABLE | PTE_USER | PTE_NX | PTE_COW)) !=
      0) {
    return VMM_ERR_INVALID;
  }

  /* Refine a huge mapping into 4 KiB entries before replacing the leaf. */
  {
    int sr = vmm_split_huge_in(pml4_phys, virt);
    if (sr != VMM_OK && sr != VMM_ERR_NOT_MAPPED) {
      return sr;
    }
  }

  flags |= PTE_PRESENT;

  uint64_t table_phys = pml4_phys;

  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if (level == 3) {
      table[index] = (phys & PTE_ADDR_MASK) | flags;
      invlpg(virt);
      return VMM_OK;
    }

    if ((entry & PTE_PRESENT) != 0) {
      if ((entry & PTE_HUGE) != 0) {
        /* A 2 MiB or 1 GiB mapping cannot be refined to a 4 KiB page here. */
        return VMM_ERR_HUGE;
      }
      table_phys = entry & PTE_ADDR_MASK;
      continue;
    }

    uint64_t new_table = alloc_zeroed_table();
    if (new_table == 0) {
      return VMM_ERR_NOMEM;
    }

    /* Table pages themselves must be writable so we can walk them later. */
    table[index] = new_table | PTE_PRESENT | PTE_WRITABLE;
    table_phys = new_table;
  }

  return VMM_ERR_INVALID;
}

static bool table_is_empty(uint64_t table_phys) {
  const uint64_t *table = (const uint64_t *)(hhdm + table_phys);
  for (uint64_t i = 0; i < TABLE_ENTRIES; i++) {
    if (table[i] != 0) {
      return false;
    }
  }
  return true;
}

int vmm_protect_in(uint64_t pml4_phys, uint64_t virt, uint64_t flags) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }
  if ((virt & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  /* Only leaf permission bits may change.  PTE_PRESENT is implicit: the
   * mapping must already exist (use vmm_unmap to remove one). */
  uint64_t perm_mask = PTE_WRITABLE | PTE_USER | PTE_NX | PTE_COW;
  if ((flags & ~(PTE_PRESENT | perm_mask)) != 0) {
    return VMM_ERR_INVALID;
  }

  {
    int sr = vmm_split_huge_in(pml4_phys, virt);
    if (sr != VMM_OK) {
      return sr;
    }
  }

  uint64_t table_phys = pml4_phys;
  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }
    if (level < 3 && (entry & PTE_HUGE) != 0) {
      /* Huge pages are not split, so their permissions cannot be changed
       * for a single 4 KiB address. */
      return VMM_ERR_HUGE;
    }

    if (level == 3) {
      table[index] = (entry & ~perm_mask) | (flags & perm_mask);
      invlpg(virt);
      return VMM_OK;
    }
    table_phys = entry & PTE_ADDR_MASK;
  }
  return VMM_ERR_INVALID;
}

int vmm_protect(uint64_t virt, uint64_t flags) {
  return vmm_protect_in(read_cr3() & PTE_ADDR_MASK, virt, flags);
}

int vmm_unmap_in(uint64_t pml4_phys, uint64_t virt) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  if ((virt & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  {
    int sr = vmm_split_huge_in(pml4_phys, virt);
    if (sr != VMM_OK) {
      return sr;
    }
  }

  uint64_t path[4]; /* physical address of the table at each level */
  uint64_t idx[4];
  uint64_t table_phys = pml4_phys;

  for (uint32_t level = 0; level < 4; level++) {
    path[level] = table_phys;
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    idx[level] = index;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }

    if (level < 3 && (entry & PTE_HUGE) != 0) {
      /* vmm_split_huge_in should have refined this. */
      return VMM_ERR_HUGE;
    }

    if (level == 3) {
      table[index] = 0;
      invlpg(virt);

      /* Reclaim now-empty page tables, but only in the user half.  Kernel
       * half tables are shared with every address space and must not be
       * freed from one address space's unmap. */
      if (idx[0] < 256) {
        for (int l = 3; l >= 1; l--) {
          uint64_t freed_table = path[l];
          if (!table_is_empty(freed_table)) {
            break;
          }
          pmm_free_frame(freed_table);
          uint64_t *parent = (uint64_t *)(hhdm + path[l - 1]);
          parent[idx[l - 1]] = 0;
        }
      }
      return VMM_OK;
    }

    table_phys = entry & PTE_ADDR_MASK;
  }

  return VMM_ERR_INVALID;
}

void vmm_dump_in(uint64_t pml4_phys, uint64_t virt) {
  static const char *names[4] = {"PML4", "PDPT", "PD", "PT"};

  serial_write("\nWALK ");
  serial_write_hex(virt);
  serial_write("\n");

  uint64_t table_phys = pml4_phys;

  for (int level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);

    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    serial_write(names[level]);
    serial_write("[");
    serial_write_hex(index);
    serial_write("] = ");
    serial_write_hex(entry);
    serial_write("\n");

    if ((entry & PTE_PRESENT) == 0) {
      serial_write("   -> NOT PRESENT\n");
      return;
    }

    if (level == 1 && (entry & PTE_HUGE) != 0) { /* 1 GiB page */
      uint64_t phys = (entry & 0x000FFFFFC0000000ULL) + (virt & 0x3FFFFFFFULL);
      serial_write("    -> 1GiB page, phys = ");
      serial_write_hex(phys);
      serial_write("\n");
      return;
    }

    if (level == 2 && (entry & PTE_HUGE) != 0) { /* 2 MiB page */
      uint64_t phys = (entry & 0x000FFFFFFFE00000ULL) + (virt & 0x1FFFFFULL);
      serial_write("    -> 2 MiB page, phys = ");
      serial_write_hex(phys);
      serial_write("\n");
      return;
    }

    table_phys = entry & PTE_ADDR_MASK;
  }

  uint64_t phys = table_phys + (virt & 0xFFF);
  serial_write("  -> 4KiB page, phys = ");
  serial_write_hex(phys);
  serial_write("\n");
}

/* ---- Wrappers that use the page table currently loaded in CR3 ---------- */

int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags) {
  return vmm_map_in(read_cr3() & PTE_ADDR_MASK, virt, phys, flags);
}

int vmm_unmap(uint64_t virt) {
  return vmm_unmap_in(read_cr3() & PTE_ADDR_MASK, virt);
}

void vmm_dump(uint64_t virt) {
  vmm_dump_in(read_cr3() & PTE_ADDR_MASK, virt);
}

/* Map a virtually-contiguous, physically-contiguous range of 4 KiB pages. */
static int map_range_in(uint64_t pml4_phys, uint64_t vstart, uint64_t vend,
                        uint64_t pstart, uint64_t flags) {
  for (uint64_t v = vstart; v < vend; v += PAGE_SIZE) {
    uint64_t p = pstart + (v - vstart);
    int r = vmm_map_in(pml4_phys, v, p, flags);
    if (r != VMM_OK) {
      return r;
    }
  }
  return VMM_OK;
}

/* Like vmm_map_in, but sets PTE_USER on every level of the walk (PML4E,
 * PDPTE, PDE and PTE) so the page is reachable from ring 3.  Kernel
 * mappings made with vmm_map_in never get PTE_USER. */
int vmm_map_user_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  if ((virt & (PAGE_SIZE - 1)) != 0 || (phys & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  if ((phys & ~PTE_ADDR_MASK) != 0) {
    return VMM_ERR_INVALID;
  }

  if ((flags & PTE_HUGE) != 0) {
    return VMM_ERR_HUGE;
  }

  if ((flags & ~(PTE_PRESENT | PTE_WRITABLE | PTE_USER | PTE_NX | PTE_COW)) !=
      0) {
    return VMM_ERR_INVALID;
  }

  {
    int sr = vmm_split_huge_in(pml4_phys, virt);
    if (sr != VMM_OK && sr != VMM_ERR_NOT_MAPPED) {
      return sr;
    }
  }

  /* Leaf gets the caller's flags plus PRESENT and USER. */
  flags |= PTE_PRESENT | PTE_USER;

  /* Intermediate entries must also carry PTE_USER, otherwise the walk
   * cannot reach a user page from ring 3. */
  uint64_t table_flags = PTE_PRESENT | PTE_WRITABLE | PTE_USER;

  uint64_t table_phys = pml4_phys;

  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if (level == 3) {
      table[index] = (phys & PTE_ADDR_MASK) | flags;
      invlpg(virt);
      return VMM_OK;
    }

    if ((entry & PTE_PRESENT) != 0) {
      if ((entry & PTE_HUGE) != 0) {
        return VMM_ERR_HUGE;
      }
      /* Ensure the intermediate entry has USER so ring 3 can traverse it. */
      if ((entry & table_flags) != table_flags) {
        table[index] = entry | table_flags;
      }
      table_phys = entry & PTE_ADDR_MASK;
      continue;
    }

    uint64_t new_table = alloc_zeroed_table();
    if (new_table == 0) {
      return VMM_ERR_NOMEM;
    }

    table[index] = new_table | table_flags;
    table_phys = new_table;
  }

  return VMM_ERR_INVALID;
}

/* ---- Huge pages and splitting ------------------------------------------ */

int vmm_split_huge_in(uint64_t pml4_phys, uint64_t virt) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  uint64_t table_phys = pml4_phys;
  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }

    if (level < 3 && (entry & PTE_HUGE) != 0) {
      if (level == 1) {
        /* Split a 1 GiB page into 512 x 2 MiB huge entries in a new PD. */
        uint64_t new_pd = alloc_zeroed_table();
        if (new_pd == 0) {
          return VMM_ERR_NOMEM;
        }
        uint64_t base = entry & PTE_ADDR_MASK;
        uint64_t flags = (entry & ~PTE_ADDR_MASK) & ~PTE_HUGE;
        uint64_t *pd = (uint64_t *)(hhdm + new_pd);
        for (uint64_t i = 0; i < TABLE_ENTRIES; i++) {
          pd[i] = (base + i * PAGE_SIZE_2M) | flags | PTE_HUGE;
        }
        uint64_t tflags =
            PTE_PRESENT | PTE_WRITABLE | ((entry & PTE_USER) ? PTE_USER : 0);
        table[index] = new_pd | tflags;
        flush_tlb_all();
        table_phys = new_pd;
        continue; /* loop increments level to 2 and reads the new PD */
      }

      if (level == 2) {
        /* Split a 2 MiB page into 512 x 4 KiB entries in a new PT. */
        uint64_t new_pt = alloc_zeroed_table();
        if (new_pt == 0) {
          return VMM_ERR_NOMEM;
        }
        uint64_t base = entry & PTE_ADDR_MASK;
        uint64_t flags = (entry & ~PTE_ADDR_MASK) & ~PTE_HUGE;
        uint64_t *pt = (uint64_t *)(hhdm + new_pt);
        for (uint64_t i = 0; i < TABLE_ENTRIES; i++) {
          pt[i] = (base + i * PAGE_SIZE) | flags;
        }
        uint64_t tflags =
            PTE_PRESENT | PTE_WRITABLE | ((entry & PTE_USER) ? PTE_USER : 0);
        table[index] = new_pt | tflags;
        flush_tlb_all();
        table_phys = new_pt;
        continue; /* loop increments level to 3 and reads the new PT */
      }

      return VMM_ERR_HUGE;
    }

    if (level == 3) {
      return VMM_OK; /* normal 4 KiB leaf */
    }

    table_phys = entry & PTE_ADDR_MASK;
  }

  return VMM_ERR_NOT_MAPPED;
}

int vmm_split_huge(uint64_t virt) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return vmm_split_huge_in(cr3 & PTE_ADDR_MASK, virt);
}

int vmm_map_huge_in(uint64_t pml4_phys, uint64_t virt, uint64_t phys,
                    uint64_t flags, uint64_t page_size) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  uint32_t target_level;
  if (page_size == PAGE_SIZE_2M) {
    target_level = 2;
  } else if (page_size == PAGE_SIZE_1G) {
    target_level = 1;
  } else {
    return VMM_ERR_INVALID;
  }

  if ((virt & (page_size - 1)) != 0 || (phys & (page_size - 1)) != 0) {
    return VMM_ERR_INVALID;
  }
  if ((phys & ~PTE_ADDR_MASK) != 0) {
    return VMM_ERR_INVALID;
  }
  if ((flags & ~(PTE_PRESENT | PTE_WRITABLE | PTE_USER | PTE_NX)) != 0) {
    return VMM_ERR_INVALID;
  }

  bool user = (flags & PTE_USER) != 0;
  uint64_t table_flags = PTE_PRESENT | PTE_WRITABLE | (user ? PTE_USER : 0);
  uint64_t leaf_flags = flags | PTE_PRESENT | PTE_HUGE;
  uint64_t table_phys = pml4_phys;

  for (uint32_t level = 0; level <= target_level; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if (level == target_level) {
      if ((entry & PTE_PRESENT) != 0) {
        return VMM_ERR_INVALID;
      }
      table[index] = (phys & PTE_ADDR_MASK) | leaf_flags;
      invlpg(virt);
      return VMM_OK;
    }

    if ((entry & PTE_PRESENT) != 0) {
      if ((entry & PTE_HUGE) != 0) {
        return VMM_ERR_HUGE;
      }
      if ((entry & table_flags) != table_flags) {
        table[index] = entry | table_flags;
      }
      table_phys = entry & PTE_ADDR_MASK;
    } else {
      uint64_t new_table = alloc_zeroed_table();
      if (new_table == 0) {
        return VMM_ERR_NOMEM;
      }
      table[index] = new_table | table_flags;
      table_phys = new_table;
    }
  }

  return VMM_ERR_INVALID;
}

int vmm_map_huge(uint64_t virt, uint64_t phys, uint64_t flags,
                 uint64_t page_size) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return vmm_map_huge_in(cr3 & PTE_ADDR_MASK, virt, phys, flags, page_size);
}

/* ---- Accessed/dirty bits ----------------------------------------------- */

int vmm_clear_ad_in(uint64_t pml4_phys, uint64_t virt) {
  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  uint64_t table_phys = pml4_phys;
  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }
    if ((entry & PTE_HUGE) != 0) {
      if ((entry & (PTE_ACCESSED | PTE_DIRTY)) != 0) {
        table[index] = entry & ~(PTE_ACCESSED | PTE_DIRTY);
        flush_tlb_all();
      }
      return VMM_OK;
    }
    if (level == 3) {
      if ((entry & (PTE_ACCESSED | PTE_DIRTY)) != 0) {
        table[index] = entry & ~(PTE_ACCESSED | PTE_DIRTY);
        invlpg(virt & ~(PAGE_SIZE - 1));
      }
      return VMM_OK;
    }
    table_phys = entry & PTE_ADDR_MASK;
  }

  return VMM_ERR_INVALID;
}

int vmm_clear_ad(uint64_t virt) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return vmm_clear_ad_in(cr3 & PTE_ADDR_MASK, virt);
}

/* ---- Copy-on-write ----------------------------------------------------- */

uint64_t vmm_break_cow_in(uint64_t pml4_phys, uint64_t virt) {
  if (hhdm == 0) {
    return 0;
  }
  virt &= ~(PAGE_SIZE - 1);

  uint64_t phys = 0;
  uint64_t flags = 0;
  if (vmm_translate_in(pml4_phys, virt, &phys, &flags) != VMM_OK) {
    return 0;
  }
  uint64_t page_phys = phys & PTE_ADDR_MASK;
  if ((flags & PTE_COW) == 0) {
    return page_phys;
  }

  uint64_t new_flags = (flags & (PTE_WRITABLE | PTE_USER | PTE_NX)) |
                       PTE_WRITABLE;
  new_flags &= ~PTE_COW;

  if (pmm_frame_refcount(page_phys) <= 1) {
    if (vmm_map_in(pml4_phys, virt, page_phys, new_flags) != VMM_OK) {
      return 0;
    }
    return page_phys;
  }

  uint64_t fresh = pmm_alloc_frame();
  if (fresh == 0) {
    return 0;
  }
  const uint8_t *src = (const uint8_t *)(hhdm + page_phys);
  uint8_t *dst = (uint8_t *)(hhdm + fresh);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    dst[i] = src[i];
  }
  if (vmm_map_in(pml4_phys, virt, fresh, new_flags) != VMM_OK) {
    pmm_free_frame(fresh);
    return 0;
  }
  pmm_free_frame(page_phys); /* drop this mapping's reference */
  return fresh;
}

uint64_t vmm_break_cow(uint64_t virt) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return vmm_break_cow_in(cr3 & PTE_ADDR_MASK, virt);
}

uint64_t vmm_get_hhdm(void) { return hhdm; }

/* Create a new user address space.  Allocates a PML4, zeroes the user half
 * (indexes 0-255), and shallow-copies the kernel half (indexes 256-511)
 * from the current CR3 page table.  The kernel-half table pages are shared
 * (not copied), so later kernel mappings are visible in all address spaces.
 * Returns the new PML4 physical address, or 0 on failure. */
uint64_t vmm_create_address_space(void) {
  if (hhdm == 0) {
    return 0;
  }

  uint64_t pml4 = vmm_create_pml4();
  if (pml4 == 0) {
    return 0;
  }

  /* Shallow-copy kernel-half PML4 entries from the current address space.
   * User half is left zero (all not-present). */
  uint64_t cur_pml4 = read_cr3() & PTE_ADDR_MASK;
  uint64_t *cur_table = (uint64_t *)(hhdm + cur_pml4);
  uint64_t *new_table = (uint64_t *)(hhdm + pml4);

  for (uint64_t i = 256; i < 512; i++) {
    uint64_t entry = cur_table[i];
    if ((entry & PTE_PRESENT) != 0) {
      new_table[i] = entry; /* share the PDPT/PD/PT page */
    }
  }

  return pml4;
}

/* Destroy a user address space.  Frees every user-half page and table
 * (PML4 indexes 0-255 only), then frees the PML4 itself.  Never frees
 * anything reachable from entries 256-511: those tables are shared with
 * the kernel and must remain valid. */
void vmm_destroy_address_space(uint64_t pml4_phys) {
  if (hhdm == 0) {
    return;
  }

  uint64_t *pml4 = (uint64_t *)(hhdm + pml4_phys);

  for (uint64_t i = 0; i < 256; i++) { /* user half only */
    uint64_t entry = pml4[i];
    if ((entry & PTE_PRESENT) == 0) {
      continue;
    }

    uint64_t pdpt_phys = entry & PTE_ADDR_MASK;
    uint64_t *pdpt = (uint64_t *)(hhdm + pdpt_phys);

    for (uint64_t j = 0; j < 512; j++) {
      uint64_t pdpt_entry = pdpt[j];
      if ((pdpt_entry & PTE_PRESENT) == 0) {
        continue;
      }
      if ((pdpt_entry & PTE_HUGE) != 0) {
        /* 1 GiB page: free every 4 KiB frame backing it. */
        uint64_t base = pdpt_entry & PTE_ADDR_MASK;
        for (uint64_t off = 0; off < PAGE_SIZE_1G; off += PAGE_SIZE) {
          pmm_free_frame(base + off);
        }
        continue;
      }
      uint64_t pd_phys = pdpt_entry & PTE_ADDR_MASK;
      uint64_t *pd = (uint64_t *)(hhdm + pd_phys);

      for (uint64_t k = 0; k < 512; k++) {
        uint64_t pd_entry = pd[k];
        if ((pd_entry & PTE_PRESENT) == 0) {
          continue;
        }
        if ((pd_entry & PTE_HUGE) != 0) {
          /* 2 MiB page: free every 4 KiB frame backing it. */
          uint64_t base = pd_entry & PTE_ADDR_MASK;
          for (uint64_t off = 0; off < PAGE_SIZE_2M; off += PAGE_SIZE) {
            pmm_free_frame(base + off);
          }
          continue;
        }
        uint64_t pt_phys = pd_entry & PTE_ADDR_MASK;
        uint64_t *pt = (uint64_t *)(hhdm + pt_phys);

        for (uint64_t l = 0; l < 512; l++) {
          uint64_t pt_entry = pt[l];
          if ((pt_entry & PTE_PRESENT) == 0) {
            continue;
          }
          /* Free the leaf data frame. */
          pmm_free_frame(pt_entry & PTE_ADDR_MASK);
        }
        /* Free the page table page. */
        pmm_free_frame(pt_phys);
      }

      /* Free the page directory page. */
      pmm_free_frame(pd_phys);
    }

    /* Free the page directory pointer table page. */
    pmm_free_frame(pdpt_phys);
  }

  /* Free the PML4 itself. */
  pmm_free_frame(pml4_phys);
}

/* Memory types whose frames must stay reachable through the HHDM after we
 * switch to our own page tables. The stack, the Limine response structures,
 * the framebuffer and the PMM bitmap all live in HHDM-reached memory, so
 * these ranges must remain mapped. RESERVED, BAD_MEMORY and anything else
 * are deliberately skipped (one reserved entry is ~12 GiB). */
static bool memmap_type_hhdm(uint64_t type) {
  switch (type) {
  case LIMINE_MEMMAP_USABLE:
  case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
  case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES:
  case LIMINE_MEMMAP_FRAMEBUFFER:
  case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
  case LIMINE_MEMMAP_ACPI_NVS:
    return true;
  default:
    return false;
  }
}

/* Build the kernel's own PML4 and return its physical address.
 *
 * The PML4 maps:
 *   * the kernel image (.text read-only+executable, .rodata read-only+NX,
 *     .data/.bss writable+NX) at its virtual addresses, and
 *   * the HHDM for every memory type we must keep reachable (see
 *     memmap_type_hhdm), so the stack, Limine's response structures, the
 *     framebuffer and the PMM bitmap remain valid after the CR3 switch.
 *
 * All table pages are allocated from the PMM and written through the HHDM.
 * While this runs, CR3 still points at Limine's tables, which already map
 * the HHDM, so every hhdm + phys access below is valid.
 */
uint64_t vmm_kernel_init(uint64_t hhdm_offset,
                         struct limine_memmap_response *mm,
                         struct limine_executable_address_response *exec_addr) {
  vmm_init(hhdm_offset);

  uint64_t pml4 = vmm_create_pml4();
  if (pml4 == 0) {
    serial_write("VMM: failed to allocate kernel PML4\n");
    return 0;
  }

  serial_write("VMM: new kernel PML4 phys: ");
  serial_write_hex(pml4);
  serial_write("\n");

  /* Bit 63 (NX) of a PTE only has meaning when EFER.NXE is set; otherwise
   * programming it triggers a reserved-bit page fault when the entry is
   * used. Read EFER once and gate the NX bit on it. */
  uint64_t efer = rdmsr(0xC0000080);
  bool nx_enabled = (efer & (1ULL << 11)) != 0;
  serial_write("VMM: EFER.NXE: ");
  serial_write(nx_enabled ? "ON" : "OFF");
  serial_write("\n");
  uint64_t nx = nx_enabled ? PTE_NX : 0;

  uint64_t virt_base = exec_addr->virtual_base;
  uint64_t phys_base = exec_addr->physical_base;

  serial_write("VMM: kernel virtual_base: ");
  serial_write_hex(virt_base);
  serial_write(" physical_base: ");
  serial_write_hex(phys_base);
  serial_write("\n");

  /* Section permissions:
   *   .text   : present, read-only, executable   (no NX)
   *   .rodata : present, read-only,    NX if available
   *   .data   : present, writable,     NX if available (.bss is included)
   * phys = virt - virtual_base + physical_base */
  uint64_t text_flags = PTE_PRESENT;
  uint64_t rodata_flags = PTE_PRESENT | nx;
  uint64_t data_flags = PTE_PRESENT | PTE_WRITABLE | nx;

  serial_write("VMM: .text [");
  serial_write_hex((uint64_t)__text_start);
  serial_write(" - ");
  serial_write_hex((uint64_t)__text_end);
  serial_write("]\nVMM: .rodata [");
  serial_write_hex((uint64_t)__rodata_start);
  serial_write(" - ");
  serial_write_hex((uint64_t)__rodata_end);
  serial_write("]\nVMM: .data/.bss [");
  serial_write_hex((uint64_t)__data_start);
  serial_write(" - ");
  serial_write_hex((uint64_t)__data_end);
  serial_write("]\n");

  {
    uint64_t vstart = align_down((uint64_t)__text_start, PAGE_SIZE);
    uint64_t vend = align_up((uint64_t)__text_end, PAGE_SIZE);
    uint64_t pstart = phys_base + (vstart - virt_base);
    if (map_range_in(pml4, vstart, vend, pstart, text_flags) != VMM_OK) {
      serial_write("VMM: failed to map .text\n");
      return 0;
    }
  }
  {
    uint64_t vstart = align_down((uint64_t)__rodata_start, PAGE_SIZE);
    uint64_t vend = align_up((uint64_t)__rodata_end, PAGE_SIZE);
    uint64_t pstart = phys_base + (vstart - virt_base);
    if (map_range_in(pml4, vstart, vend, pstart, rodata_flags) != VMM_OK) {
      serial_write("VMM: failed to map .rodata\n");
      return 0;
    }
  }
  {
    uint64_t vstart = align_down((uint64_t)__data_start, PAGE_SIZE);
    uint64_t vend = align_up((uint64_t)__data_end, PAGE_SIZE);
    uint64_t pstart = phys_base + (vstart - virt_base);
    if (map_range_in(pml4, vstart, vend, pstart, data_flags) != VMM_OK) {
      serial_write("VMM: failed to map .data/.bss\n");
      return 0;
    }
  }

  /* Map the HHDM so everything reached through it stays valid after the
   * switch. BOOTLOADER_RECLAIMABLE frames are mapped but never freed. */
  if (mm != NULL) {
    for (uint64_t i = 0; i < mm->entry_count; i++) {
      struct limine_memmap_entry *e = mm->entries[i];

      if (!memmap_type_hhdm(e->type)) {
        continue;
      }

      uint64_t start = align_down(e->base, PAGE_SIZE);
      uint64_t end = align_up(e->base + e->length, PAGE_SIZE);
      uint64_t virt = hhdm_offset + start;

      if (map_range_in(pml4, virt, virt + (end - start), start,
                       PTE_PRESENT | PTE_WRITABLE | nx) != VMM_OK) {
        serial_write("VMM: failed to map HHDM range\n");
        return 0;
      }
    }
  }

  /* Ensure every kernel-half PML4 entry (256-511) points to a valid PDPT
   * page, even if that PDPT is otherwise empty.  This keeps the shallow
   * copy in vmm_create_address_space stable: later kernel mappings made
   * through the kernel PML4 won't create entries that existing user
   * address spaces missed. */
  {
    uint64_t *pml4_table = (uint64_t *)(hhdm + pml4);
    for (uint64_t i = 256; i < 512; i++) {
      if ((pml4_table[i] & PTE_PRESENT) == 0) {
        uint64_t pdpt = alloc_zeroed_table();
        if (pdpt == 0) {
          serial_write("VMM: failed to populate kernel PML4 entry\n");
          return 0;
        }
        pml4_table[i] = pdpt | PTE_PRESENT | PTE_WRITABLE;
      }
    }
  }

  return pml4;
}

/* ---- Translation -------------------------------------------------------- */

/* Walk `pml4_phys` and translate `virt`.  On success writes the physical
 * address (including any offset into a huge page) to *phys_out and the raw
 * leaf entry to *flags_out.  Handles 1 GiB / 2 MiB huge pages.  Used by the
 * ELF loader to detect already-mapped pages and by the syscall dispatcher
 * to safely validate user pointers without risking a kernel page fault. */
int vmm_translate_in(uint64_t pml4_phys, uint64_t virt, uint64_t *phys_out,
                     uint64_t *flags_out) {
  if (hhdm == 0 || phys_out == NULL) {
    return VMM_ERR_NO_HHDM;
  }

  uint64_t table_phys = pml4_phys;

  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }

    if (level == 3) {
      *phys_out = (entry & PTE_ADDR_MASK) | (virt & (PAGE_SIZE - 1));
      if (flags_out != NULL) {
        *flags_out = entry;
      }
      return VMM_OK;
    }

    if ((entry & PTE_HUGE) != 0) {
      /* Huge leaf at PDPT (1 GiB) or PD (2 MiB) level.  The page offset is
       * the shift for the current level (30 bits at PDPT, 21 bits at PD). */
      uint32_t shift = shifts[level];
      uint64_t mask = (1ULL << shift) - 1;
      *phys_out = (entry & PTE_ADDR_MASK & ~mask) | (virt & mask);
      if (flags_out != NULL) {
        *flags_out = entry;
      }
      return VMM_OK;
    }

    table_phys = entry & PTE_ADDR_MASK;
  }

  return VMM_ERR_NOT_MAPPED;
}

/* Same as vmm_translate_in, but walks the page tables currently loaded in
 * CR3 (i.e. the address space active right now). */
int vmm_translate(uint64_t virt, uint64_t *phys_out, uint64_t *flags_out) {
  uint64_t cr3;
  __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));
  return vmm_translate_in(cr3 & PTE_ADDR_MASK, virt, phys_out, flags_out);
}
