#ifndef SLAB_H
#define SLAB_H

#include <stddef.h>
#include <stdint.h>

/* Fixed-size kernel object allocator backed by whole PMM frames.
 * Size classes are 16, 32, 64, 128, 256, 512, 1024 and 2048 bytes.
 * Empty slab pages are returned to the PMM. */
void slab_init(uint64_t hhdm_offset);

void *slab_alloc(size_t size);
void slab_free(void *ptr);

/* Diagnostics. */
uint64_t slab_pages(void);        /* slab pages currently held from the PMM */
uint64_t slab_in_use(void);       /* live objects across all caches */
uint64_t slab_total_objects(void); /* object slots across all caches */

#endif
