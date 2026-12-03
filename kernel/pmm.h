#ifndef PMM_H
#define PMM_H

#include "limine.h"
#include <stdbool.h>
#include <stdint.h>

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset);

uint64_t pmm_alloc_frame(void);

void pmm_free_frame(uint64_t phys);

uint64_t pmm_free_count(void);

/* Statistics and sanity checks. */
uint64_t pmm_total_frames(void);  /* number of frames tracked in the bitmap */
uint64_t pmm_used_frames(void);   /* total - free */
bool pmm_is_frame_free(uint64_t phys); /* false for out-of-range/unaligned */
void pmm_assert_consistent(void); /* logs an error if used+free != total */

#endif
