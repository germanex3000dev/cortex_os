#ifndef KMALLOC_H
#define KMALLOC_H

#include <stddef.h>
#include <stdint.h>

/*
 * Tiny kernel heap: a bump allocator over PMM frames with a first-fit free
 * list.  Blocks have a 32-byte header so payloads are 16-byte aligned.
 *
 * Not thread-safe (no scheduler yet).  free() coalesces adjacent free blocks
 * and returns whole empty pages to the PMM.  It is meant for short-lived
 * kernel bookkeeping such as path buffers and process file-descriptor state.
 */

/* Initialise the heap.  hhdm_offset is used to reach freshly allocated
 * physical frames.  Call once, after pmm_init(). */
void kmalloc_init(uint64_t hhdm_offset);

void *kmalloc(size_t size);
void *kzalloc(size_t size);
void kfree(void *ptr);

void *krealloc(void *ptr, size_t new_size);

/* Diagnostics. */
uint64_t kmalloc_used(void);
uint64_t kmalloc_free_bytes(void);
uint64_t kmalloc_pages(void); /* heap frames currently held from the PMM */

#endif
