#ifndef PMM_H
#define PMM_H

#include "limine.h"
#include <stdint.h>

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset);

uint64_t pmm_alloc_frame(void);

void pmm_free_frame(uint64_t phys);

uint64_t pmm_free_count(void);

#endif
