#include "pmm.h"
#include "limine.h"
#include "serial.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FRAME_SIZE 4096

static uint64_t top_adress;   /* Highest usable byte + 1 */
static uint64_t frame_count;  /* How many 4KiB frames up to that adress */
static uint64_t bitmap_bytes; /* How many bytes the bitmap needs */
static uint8_t *bitmap;       /* virtual adress of the bitmap */
static uint64_t bitmap_phys;  /* physical address of the bitmap */
static uint64_t free_frames;
static uint64_t g_hhdm;       /* HHDM offset, for reaching bitmap/refcounts */
static uint16_t *refcounts;   /* per-frame reference count (NULL if unavailable) */

/* Bounds-checked bitmap helpers.  A frame index outside [0, frame_count)
 * indicates a bug in a caller (ELF loader, heap, VMM, or syscall path), so
 * we log it rather than silently writing past the bitmap. */
static inline bool frame_valid(uint64_t frame) {
  if (frame >= frame_count || bitmap == NULL) {
    serial_write("PMM: frame index out of range: ");
    serial_write_hex(frame);
    serial_write("\n");
    return false;
  }
  return true;
}

static inline void bitmap_set(uint64_t frame) {
  if (!frame_valid(frame)) {
    return;
  }
  bitmap[frame / 8] |= (uint8_t)(1u << (frame % 8));
}

static inline void bitmap_clear(uint64_t frame) {
  if (!frame_valid(frame)) {
    return;
  }
  bitmap[frame / 8] &= (uint8_t)~(1u << (frame % 8));
}

static inline bool bitmap_test(uint64_t frame) {
  if (!frame_valid(frame)) {
    return true; /* treat out-of-range as "in use" so callers don't allocate it */
  }
  return (bitmap[frame / 8] & (uint8_t)(1u << (frame % 8))) != 0;
}

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset) {
  g_hhdm = hhdm_offset;
  top_adress = 0;

  for (uint64_t i = 0; i < mm->entry_count; i++) {
    struct limine_memmap_entry *e = mm->entries[i];

    if (e->type != LIMINE_MEMMAP_USABLE) {
      continue; /* Ignore everything thats not free RAM */
    }

    uint64_t end = e->base + e->length;
    if (end > top_adress) {
      top_adress = end;
    }
  }

  frame_count = top_adress / FRAME_SIZE;
  bitmap_bytes = (frame_count + 7) / 8;

  for (uint64_t i = 0; i < mm->entry_count; i++) {
    struct limine_memmap_entry *e = mm->entries[i];

    if (e->type != LIMINE_MEMMAP_USABLE)
      continue; /* we ignore the not free RAM again*/
    if (e->base < 0x100000)
      continue;
    if (e->length < bitmap_bytes)
      continue;

    bitmap_phys = e->base;
    break;
  }

  if (bitmap_phys == 0) {
    serial_write("PMM: no space for bitmap!\n");
    return;
  }

  bitmap = (uint8_t *)(bitmap_phys + hhdm_offset);

  /* Start with every frame marked as used. */
  for (uint64_t frame = 0; frame < frame_count; frame++) {
    bitmap_set(frame);
  }

  /* Free only the frames that Limine reports as usable RAM. */
  for (uint64_t i = 0; i < mm->entry_count; i++) {
    struct limine_memmap_entry *e = mm->entries[i];

    if (e->type != LIMINE_MEMMAP_USABLE) {
      continue;
    }

    uint64_t first = (e->base + FRAME_SIZE - 1) / FRAME_SIZE;
    uint64_t last = (e->base + e->length) / FRAME_SIZE;
    if (last > frame_count) {
      last = frame_count;
    }

    for (uint64_t frame = first; frame < last; frame++) {
      bitmap_clear(frame);
    }
  }

  /* The bitmap itself sits in usable RAM, so reserve its frames. */
  uint64_t bitmap_first = bitmap_phys / FRAME_SIZE;
  uint64_t bitmap_last =
      (bitmap_phys + bitmap_bytes + FRAME_SIZE - 1) / FRAME_SIZE;
  if (bitmap_last > frame_count) {
    bitmap_last = frame_count;
  }

  for (uint64_t frame = bitmap_first; frame < bitmap_last; frame++) {
    bitmap_set(frame);
  }

  /* Never hand out physical address zero. */
  bitmap_set(0);

  free_frames = 0;
  for (uint64_t frame = 0; frame < frame_count; frame++) {
    if (!bitmap_test(frame)) {
      free_frames++;
    }
  }

  /* Allocate a contiguous run of frames for the per-frame reference counts
   * used by copy-on-write and shared mappings.  Reserve them in the bitmap
   * before initializing the counts so they are never handed out. */
  refcounts = NULL;
  {
    uint64_t rc_bytes = frame_count * sizeof(uint16_t);
    uint64_t rc_frames = (rc_bytes + FRAME_SIZE - 1) / FRAME_SIZE;
    uint64_t run_start = 0;
    uint64_t run_len = 0;
    bool found = false;
    for (uint64_t f = 0; f < frame_count; f++) {
      if (!bitmap_test(f)) {
        if (run_len == 0) {
          run_start = f;
        }
        run_len++;
        if (run_len == rc_frames) {
          found = true;
          break;
        }
      } else {
        run_len = 0;
      }
    }
    if (found) {
      for (uint64_t f = run_start; f < run_start + rc_frames; f++) {
        bitmap_set(f);
        free_frames--;
      }
      uint8_t *raw = (uint8_t *)(g_hhdm + run_start * FRAME_SIZE);
      for (uint64_t i = 0; i < rc_frames * FRAME_SIZE; i++) {
        raw[i] = 0;
      }
      refcounts = (uint16_t *)raw;
      for (uint64_t f = 0; f < frame_count; f++) {
        refcounts[f] = bitmap_test(f) ? 1 : 0;
      }
      serial_write("PMM refcount frames: ");
      serial_write_hex(rc_frames);
      serial_write("\n");
    } else {
      serial_write("PMM: no space for refcount table\n");
    }
  }

  serial_write("PMM top adress: ");
  serial_write_hex(top_adress);
  serial_write("\nPMM frames: ");
  serial_write_hex(frame_count);
  serial_write("\nPMM bitmap bytes: ");
  serial_write_hex(bitmap_bytes);
  serial_write("\nPMM bitmap phys: ");
  serial_write_hex(bitmap_phys);
  serial_write("\nPMM bitmap virt: ");
  serial_write_hex((uint64_t)bitmap);
  serial_write("\nPMM free frames: ");
  serial_write_hex(free_frames);
  serial_write("\n");
}
uint64_t pmm_alloc_frame(void) {
  if (free_frames == 0) {
    return 0;
  }

  for (uint64_t f = 0; f < frame_count; f++) {
    if (!bitmap_test(f)) {
      bitmap_set(f);
      free_frames--;
      if (refcounts != NULL) {
        refcounts[f] = 1;
      }
      return f * FRAME_SIZE;
    }
  }

  return 0;
}

/* Allocate `count` physically contiguous frames starting at a physical
 * address aligned to `alignment` bytes (must be a power of two and at least
 * FRAME_SIZE). Returns the base physical address, or 0 on failure. */
uint64_t pmm_alloc_contiguous_aligned(uint64_t count, uint64_t alignment) {
  if (count == 0 || count > free_frames || alignment < FRAME_SIZE ||
      (alignment & (alignment - 1)) != 0) {
    return 0;
  }

  uint64_t align_frames = alignment / FRAME_SIZE;
  uint64_t run_start = 0;
  uint64_t run_len = 0;
  for (uint64_t f = 0; f < frame_count; f++) {
    if (!bitmap_test(f)) {
      if (run_len == 0) {
        /* Start a run here only if the window can become aligned. */
        run_start = f;
      }
      run_len++;
      if (align_frames > 1) {
        uint64_t aligned_start = run_start;
        if ((aligned_start % align_frames) != 0) {
          aligned_start += align_frames - (aligned_start % align_frames);
        }
        if (f + 1 >= aligned_start + count) {
          for (uint64_t i = 0; i < count; i++) {
            bitmap_set(aligned_start + i);
            if (refcounts != NULL) {
              refcounts[aligned_start + i] = 1;
            }
          }
          free_frames -= count;
          return aligned_start * FRAME_SIZE;
        }
      } else if (run_len == count) {
        for (uint64_t i = 0; i < count; i++) {
          bitmap_set(run_start + i);
          if (refcounts != NULL) {
            refcounts[run_start + i] = 1;
          }
        }
        free_frames -= count;
        return run_start * FRAME_SIZE;
      }
    } else {
      run_len = 0;
    }
  }

  return 0;
}

/* Allocate `count` physically contiguous frames with frame alignment. */
uint64_t pmm_alloc_contiguous(uint64_t count) {
  return pmm_alloc_contiguous_aligned(count, FRAME_SIZE);
}

void pmm_free_frame(uint64_t phys) {
  uint64_t f = phys / FRAME_SIZE;

  if (phys % FRAME_SIZE != 0 || f >= frame_count) {
    serial_write("PMM: bad free adress!\n");
    return;
  }

  if (!bitmap_test(f)) {
    serial_write("PMM: double free!\n");
    return;
  }

  /* Decrement the reference count; only release the frame at zero. */
  if (refcounts != NULL) {
    if (refcounts[f] > 1) {
      refcounts[f]--;
      return;
    }
    refcounts[f] = 0;
  }

  bitmap_clear(f);
  free_frames++;
}

/* Add another reference to an allocated frame. */
bool pmm_ref_frame(uint64_t phys) {
  if (phys % FRAME_SIZE != 0) {
    return false;
  }
  uint64_t f = phys / FRAME_SIZE;
  if (f >= frame_count || bitmap == NULL || refcounts == NULL ||
      !bitmap_test(f) || refcounts[f] == 0 || refcounts[f] == UINT16_MAX) {
    return false;
  }
  refcounts[f]++;
  return true;
}

uint16_t pmm_frame_refcount(uint64_t phys) {
  if (phys % FRAME_SIZE != 0) {
    return 0;
  }
  uint64_t f = phys / FRAME_SIZE;
  if (f >= frame_count || bitmap == NULL || refcounts == NULL) {
    return 0;
  }
  return refcounts[f];
}

uint64_t pmm_free_count(void) { return free_frames; }

uint64_t pmm_total_frames(void) { return frame_count; }

uint64_t pmm_used_frames(void) {
  return frame_count > free_frames ? frame_count - free_frames : 0;
}

bool pmm_is_frame_free(uint64_t phys) {
  if (phys % FRAME_SIZE != 0) {
    return false;
  }
  uint64_t f = phys / FRAME_SIZE;
  if (f >= frame_count || bitmap == NULL) {
    return false;
  }
  return !bitmap_test(f);
}

void pmm_assert_consistent(void) {
  /* A quick check that the cached counter still matches the bitmap. */
  uint64_t counted_free = 0;
  if (bitmap == NULL) {
    serial_write("PMM: consistency check failed (no bitmap)\n");
    return;
  }
  for (uint64_t f = 0; f < frame_count; f++) {
    if (!bitmap_test(f)) {
      counted_free++;
    }
  }
  if (counted_free != free_frames) {
    serial_write("PMM: inconsistent free count (cached ");
    serial_write_hex(free_frames);
    serial_write(" vs bitmap ");
    serial_write_hex(counted_free);
    serial_write(")\n");
  }
}
