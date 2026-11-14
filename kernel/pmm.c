#include "pmm.h"
#include "limine.h"
#include "serial.h"
#include <stdbool.h>
#include <stdint.h>

#define FRAME_SIZE 4096

static uint64_t top_adress;   /* Highest usable byte + 1 */
static uint64_t frame_count;  /* How many 4KiB frames up to that adress */
static uint64_t bitmap_bytes; /* How many bytes the bitmap needs */
static uint8_t *bitmap;       /* virtual adress of the bitmap */
static uint64_t bitmap_phys;  /* physical address of the bitmap */
static uint64_t free_frames;

static inline void bitmap_set(uint64_t frame) {
  bitmap[frame / 8] |= (uint8_t)(1u << (frame % 8));
}

static inline void bitmap_clear(uint64_t frame) {
  bitmap[frame / 8] &= (uint8_t)~(1u << (frame % 8));
}

static inline bool bitmap_test(uint64_t frame) {
  return (bitmap[frame / 8] & (uint8_t)(1u << (frame % 8))) != 0;
}

void pmm_init(struct limine_memmap_response *mm, uint64_t hhdm_offset) {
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
      return f * FRAME_SIZE;
    }
  }

  return 0;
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

  bitmap_clear(f);
  free_frames++;
}

uint64_t pmm_free_count(void) { return free_frames; }
