#include "vmm.h"
#include "pmm.h"
#include "serial.h"
#include <stdint.h>

#define PAGE_SIZE 4096ULL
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

int vmm_map(uint64_t virt, uint64_t phys, uint64_t flags) {
  static const uint32_t shifts[4] = {39, 30, 21, 12};

  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  if ((virt & (PAGE_SIZE - 1)) != 0 || (phys & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  if ((phys & ~PTE_ADDR_MASK) != 0) {
    return VMM_ERR_INVALID;
  }

  flags &= 0xFFF;
  if ((flags & PTE_HUGE) != 0) {
    return VMM_ERR_INVALID;
  }

  uint64_t table_phys = read_cr3() & PTE_ADDR_MASK;

  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if (level == 3) {
      table[index] = (phys & PTE_ADDR_MASK) | flags | PTE_PRESENT;
      invlpg(virt);
      return VMM_OK;
    }

    if ((entry & PTE_PRESENT) != 0) {
      if ((entry & PTE_HUGE) != 0) {
        /* A 2 MiB or 1 GiB mapping cannot be refined to a 4 KiB page here. */
        return VMM_ERR_HUGE;
      }

      uint64_t required = PTE_PRESENT | PTE_WRITABLE;
      if ((flags & PTE_USER) != 0) {
        required |= PTE_USER;
      }
      if ((entry & required) != required) {
        table[index] = entry | required;
      }

      table_phys = entry & PTE_ADDR_MASK;
      continue;
    }

    uint64_t new_table = alloc_zeroed_table();
    if (new_table == 0) {
      return VMM_ERR_NOMEM;
    }

    uint64_t table_flags = PTE_PRESENT | PTE_WRITABLE;
    if ((flags & PTE_USER) != 0) {
      table_flags |= PTE_USER;
    }

    table[index] = new_table | table_flags;
    table_phys = new_table;
  }

  return VMM_ERR_INVALID;
}

int vmm_unmap(uint64_t virt) {
  static const uint32_t shifts[4] = {39, 30, 21, 12};

  if (hhdm == 0) {
    return VMM_ERR_NO_HHDM;
  }

  if ((virt & (PAGE_SIZE - 1)) != 0) {
    return VMM_ERR_INVALID;
  }

  uint64_t table_phys = read_cr3() & PTE_ADDR_MASK;

  for (uint32_t level = 0; level < 4; level++) {
    uint64_t *table = (uint64_t *)(hhdm + table_phys);
    uint64_t index = (virt >> shifts[level]) & 0x1FF;
    uint64_t entry = table[index];

    if ((entry & PTE_PRESENT) == 0) {
      return VMM_ERR_NOT_MAPPED;
    }

    if (level < 3 && (entry & PTE_HUGE) != 0) {
      /* The address is covered by a 2 MiB or 1 GiB page, not a 4 KiB entry. */
      return VMM_ERR_HUGE;
    }

    if (level == 3) {
      table[index] = 0;
      invlpg(virt);
      return VMM_OK;
    }

    table_phys = entry & PTE_ADDR_MASK;
  }

  return VMM_ERR_INVALID;
}

void vmm_dump(uint64_t virt) {
  static const uint32_t shifts[4] = {39, 30, 21, 12};
  static const char *names[4] = {"PML4", "PDPT", "PD", "PT"};

  serial_write("\nWALK ");
  serial_write_hex(virt);
  serial_write("\n");

  uint64_t table_phys = read_cr3() & PTE_ADDR_MASK;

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
