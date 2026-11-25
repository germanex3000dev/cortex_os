#ifndef ELF_H
#define ELF_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Minimal ELF64 loader for user-space programs (ET_EXEC, x86-64).
 *
 * elf_load() maps every PT_LOAD segment into the given user address space
 * (allocating frames from the PMM, zeroing them first so .bss is clean) and
 * returns the entry point the shell should IRETQ to.
 */

/* Quick check used by the shell before attempting a load. */
bool elf_present(const void *image, uint64_t size);

/*
 * Load `image` into user address space `pml4` (a physical PML4 address).
 * hhdm_offset is needed to reach freshly allocated frames for copying.
 * On success writes the program entry point to *entry_out and returns 0.
 * On failure returns -1 (diagnostics go to serial).
 */
int elf_load(uint64_t pml4, const void *image, uint64_t size,
             uint64_t hhdm_offset, uint64_t *entry_out);

#endif
