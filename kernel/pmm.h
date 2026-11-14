#ifndef PMM_H
#define PMM_H

#include "limine.h"
#include <stdint.h>

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset);

#endif
