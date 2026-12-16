#ifndef PMM_H
#define PMM_H

#include "limine.h"
#include <stdbool.h>
#include <stdint.h>

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset);

uint64_t pmm_alloc_frame(void);

/* Allocate `count` physically contiguous frames; returns base phys or 0. */
uint64_t pmm_alloc_contiguous(uint64_t count);

/* Like pmm_alloc_contiguous, but also aligned to `alignment` bytes (power of
 * two, >= 4096).  Used for huge-page backing allocations. */
uint64_t pmm_alloc_contiguous_aligned(uint64_t count, uint64_t alignment);

/* Drop one reference to a frame. Only frees the frame when the count hits 0. */
void pmm_free_frame(uint64_t phys);

/* Add a reference to an already-allocated frame (for COW/shared mappings). */
bool pmm_ref_frame(uint64_t phys);

/* Current reference count of a frame (0 if free/out of range). */
uint16_t pmm_frame_refcount(uint64_t phys);

uint64_t pmm_free_count(void);

/* Statistics and sanity checks. */
uint64_t pmm_total_frames(void);  /* number of frames tracked in the bitmap */
uint64_t pmm_used_frames(void);   /* total - free */
bool pmm_is_frame_free(uint64_t phys); /* false for out-of-range/unaligned */
void pmm_assert_consistent(void); /* logs an error if used+free != total */

#endif
