#include "elf.h"
#include "pmm.h"
#include "process.h"
#include "serial.h"
#include "vmm.h"

#include <stddef.h>

/* ---- ELF64 on-disk structures ------------------------------------------ */

struct elf64_ehdr {
  uint8_t e_ident[16];
  uint16_t e_type;
  uint16_t e_machine;
  uint32_t e_version;
  uint64_t e_entry;
  uint64_t e_phoff;
  uint64_t e_shoff;
  uint32_t e_flags;
  uint16_t e_ehsize;
  uint16_t e_phentsize;
  uint16_t e_phnum;
  uint16_t e_shentsize;
  uint16_t e_shnum;
  uint16_t e_shstrndx;
};

struct elf64_phdr {
  uint32_t p_type;
  uint32_t p_flags;
  uint64_t p_offset;
  uint64_t p_vaddr;
  uint64_t p_paddr;
  uint64_t p_filesz;
  uint64_t p_memsz;
  uint64_t p_align;
};

#define EI_CLASS   4
#define EI_DATA    5
#define ELFCLASS64 2
#define ELFDATA2LSB 1

#define ET_EXEC 2
#define ET_DYN  3
#define EM_X86_64 62

#define PT_LOAD 1

#define PF_X 1
#define PF_W 2
#define PF_R 4

static const struct elf64_ehdr *as_ehdr(const void *image, uint64_t size) {
  if (image == NULL || size < sizeof(struct elf64_ehdr)) {
    return NULL;
  }
  return (const struct elf64_ehdr *)image;
}

bool elf_present(const void *image, uint64_t size) {
  const struct elf64_ehdr *eh = as_ehdr(image, size);
  if (eh == NULL) {
    return false;
  }
  return eh->e_ident[0] == 0x7F && eh->e_ident[1] == 'E' &&
         eh->e_ident[2] == 'L' && eh->e_ident[3] == 'F' &&
         eh->e_ident[EI_CLASS] == ELFCLASS64 &&
         eh->e_ident[EI_DATA] == ELFDATA2LSB && eh->e_machine == EM_X86_64 &&
         (eh->e_type == ET_EXEC || eh->e_type == ET_DYN);
}

static void zero_frame(uint64_t phys, uint64_t hhdm) {
  uint8_t *p = (uint8_t *)(hhdm + phys);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    p[i] = 0;
  }
}

/* Bit 63 of a PTE only means "no-execute" when EFER.NXE is set. */
static bool nx_available(void) {
  uint32_t low, high;
  __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(0xC0000080u));
  return (high & (1u << 11)) != 0;
}

int elf_load(uint64_t pml4, const void *image, uint64_t size,
             uint64_t hhdm_offset, uint64_t *entry_out) {
  const struct elf64_ehdr *eh = as_ehdr(image, size);

  if (!elf_present(image, size)) {
    serial_write("ELF: bad header\n");
    return -1;
  }
  if (hhdm_offset == 0 || entry_out == NULL) {
    serial_write("ELF: bad arguments\n");
    return -1;
  }
  if (eh->e_phoff == 0 || eh->e_phnum == 0 ||
      eh->e_phentsize < sizeof(struct elf64_phdr)) {
    serial_write("ELF: no program headers\n");
    return -1;
  }
  if (eh->e_phoff + (uint64_t)eh->e_phnum * eh->e_phentsize > size) {
    serial_write("ELF: program headers overrun file\n");
    return -1;
  }

  bool nx = nx_available();
  bool entry_valid = false;
  uint64_t entry = eh->e_entry;

  for (uint16_t i = 0; i < eh->e_phnum; i++) {
    const struct elf64_phdr *ph =
        (const struct elf64_phdr *)((const uint8_t *)image + eh->e_phoff +
                                    (uint64_t)i * eh->e_phentsize);

    if (ph->p_type != PT_LOAD || ph->p_memsz == 0) {
      continue;
    }

    if (ph->p_filesz > ph->p_memsz) {
      serial_write("ELF: filesz > memsz\n");
      return -1;
    }
    if (ph->p_offset > size || ph->p_filesz > size ||
        ph->p_offset + ph->p_filesz > size) {
      serial_write("ELF: segment overruns file\n");
      return -1;
    }
    if (ph->p_vaddr >= USER_VMA_LIMIT ||
        ph->p_vaddr + ph->p_memsz < ph->p_vaddr ||
        ph->p_vaddr + ph->p_memsz > USER_VMA_LIMIT) {
      serial_write("ELF: segment outside user space\n");
      return -1;
    }

    if (entry >= ph->p_vaddr && entry < ph->p_vaddr + ph->p_memsz) {
      entry_valid = true;
    }

    uint64_t leaf_flags = PTE_USER;
    if ((ph->p_flags & PF_W) != 0) {
      leaf_flags |= PTE_WRITABLE;
    }
    if ((ph->p_flags & PF_X) == 0 && nx) {
      leaf_flags |= PTE_NX;
    }

    uint64_t page_start = ph->p_vaddr & ~(PAGE_SIZE - 1);
    uint64_t page_end =
        (ph->p_vaddr + ph->p_memsz + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);

    for (uint64_t page = page_start; page < page_end; page += PAGE_SIZE) {
      /* Reuse a page if a previous segment already mapped it (segments that
       * share a page), otherwise allocate, zero and map a fresh frame. */
      uint64_t phys;
      uint64_t existing_phys = 0;
      uint64_t existing_flags = 0;
      if (vmm_translate_in(pml4, page, &existing_phys, &existing_flags) !=
          VMM_OK) {
        if (!process_reserve_page()) {
          serial_write("ELF: page limit exceeded\n");
          return -1;
        }
        phys = pmm_alloc_frame();
        if (phys == 0) {
          process_release_page();
          serial_write("ELF: out of memory\n");
          return -1;
        }
        zero_frame(phys, hhdm_offset);
        if (vmm_map_user_in(pml4, page, phys, leaf_flags) != VMM_OK) {
          process_release_page();
          pmm_free_frame(phys);
          serial_write("ELF: failed to map page\n");
          return -1;
        }
      } else {
        /* Segments can share a page.  Merge permissions so the page stays
         * writable if any segment needs it, and executable if any segment is
         * executable (NX only when every segment forbids exec). */
        uint64_t merged =
            leaf_flags | (existing_flags & (PTE_WRITABLE | PTE_USER));
        merged &= ~PTE_NX;
        if ((leaf_flags & PTE_NX) != 0 && (existing_flags & PTE_NX) != 0) {
          merged |= PTE_NX;
        }
        if (vmm_protect_in(pml4, page, merged) != VMM_OK) {
          serial_write("ELF: failed to update page flags\n");
          return -1;
        }
        phys = existing_phys;
      }

      /* Copy the part of this page backed by file data. */
      uint64_t lo = page > ph->p_vaddr ? page : ph->p_vaddr;
      uint64_t seg_end = ph->p_vaddr + ph->p_filesz;
      uint64_t hi = (page + PAGE_SIZE) < seg_end ? (page + PAGE_SIZE) : seg_end;
      if (lo < hi) {
        const uint8_t *src =
            (const uint8_t *)image + ph->p_offset + (lo - ph->p_vaddr);
        uint8_t *dst = (uint8_t *)(hhdm_offset + phys + (lo - page));
        for (uint64_t n = 0; n < hi - lo; n++) {
          dst[n] = src[n];
        }
      }
    }
  }

  if (!entry_valid) {
    serial_write("ELF: entry point outside any segment\n");
    return -1;
  }

  *entry_out = entry;
  return 0;
}
