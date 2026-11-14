#include "font8x8.h"
#include "gdt.h"
#include "idt.h"
#include "io.h"
#include "limine.h"
#include "pmm.h"
#include "serial.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- Limine protocol requests ------------------------------------------ */

__attribute__((
    used, section(".limine_requests_start_marker"))) static volatile uint64_t
    limine_requests_start_marker[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests"))) static volatile uint64_t
    limine_base_revision[] = LIMINE_BASE_REVISION(5);

__attribute__((
    used,
    section(
        ".limine_requests"))) static volatile struct limine_framebuffer_request
    framebuffer_request = {
        .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
        .revision = 0,
        .response = NULL,
};

__attribute__((
    used,
    section(".limine_requests"))) static volatile struct limine_memmap_request
    memmap_request = {
        .id = LIMINE_MEMMAP_REQUEST_ID,
        .revision = 0,
        .response = NULL,
};

__attribute__((
    used,
    section(".limine_requests"))) static volatile struct limine_hhdm_request
    hhdm_request = {
        .id = LIMINE_HHDM_REQUEST_ID,
        .revision = 0,
        .response = NULL,
};

__attribute__((used,
               section(".limine_requests_end_marker"))) static volatile uint64_t
    limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

/* ---- Framebuffer console ------------------------------------------------ */

static struct limine_framebuffer *fb;

static void fb_putpixel(uint64_t x, uint64_t y, uint32_t color) {
  if (fb == NULL || x >= fb->width || y >= fb->height) {
    return;
  }

  uint8_t *row = (uint8_t *)fb->address + y * fb->pitch;

  switch (fb->bpp) {
  case 32:
    ((uint32_t *)row)[x] = color;
    break;
  case 24: {
    uint8_t *p = row + x * 3;
    p[0] = (uint8_t)(color);
    p[1] = (uint8_t)(color >> 8);
    p[2] = (uint8_t)(color >> 16);
    break;
  }
  case 16:
    ((uint16_t *)row)[x] =
        (uint16_t)(((color >> 8) & 0xF800) | ((color >> 5) & 0x07E0) |
                   ((color >> 3) & 0x001F));
    break;
  default:
    break;
  }
}

static void fb_fill(uint32_t color) {
  for (uint64_t y = 0; y < fb->height; y++) {
    for (uint64_t x = 0; x < fb->width; x++) {
      fb_putpixel(x, y, color);
    }
  }
}

static void fb_fill_rect(uint64_t x, uint64_t y, uint64_t w, uint64_t h,
                         uint32_t color) {
  for (uint64_t py = y; py < y + h; py++) {
    for (uint64_t px = x; px < x + w; px++) {
      fb_putpixel(px, py, color);
    }
  }
}

/* Draws one glyph with optional horizontal glitch shearing on selected rows. */
static void fb_glyph(char c, uint64_t x, uint64_t y, uint32_t scale,
                     uint32_t color, uint32_t index) {
  unsigned char uc = (unsigned char)c;
  if (uc < 32 || uc > 126) {
    uc = '?';
  }

  for (uint32_t row = 0; row < 8; row++) {
    int64_t shear = 0;

    if ((row == 2 && (index % 3) == 0) || (row == 4 && (index % 4) == 1)) {
      shear = (int64_t)scale;
    } else if (row == 6 && (index % 2) == 0) {
      shear = -(int64_t)scale / 2;
    }

    uint8_t bits = font8x8_basic[uc][row];
    for (uint32_t col = 0; col < 8; col++) {
      if ((bits & (1u << col)) == 0) {
        continue;
      }
      fb_fill_rect(x + (int64_t)(col * scale) + shear, y + row * scale, scale,
                   scale, color);
    }
  }
}

static void fb_title(const char *s, uint64_t x, uint64_t y, uint32_t scale,
                     uint32_t color) {
  uint64_t pen = x;
  uint32_t index = 0;

  while (*s != '\0') {
    fb_glyph(*s++, pen, y, scale, color, index++);
    pen += 10 * scale; /* 8px glyph + 2px tracking */
  }
}

/* ---- Kernel entry ------------------------------------------------------- */
static const char *memmap_type_name(uint64_t type) {
  switch (type) {
  case LIMINE_MEMMAP_USABLE:
    return "USABLE";
  case LIMINE_MEMMAP_RESERVED:
    return "RESERVED";
  case LIMINE_MEMMAP_ACPI_RECLAIMABLE:
    return "ACPI_RECLAIMABLE";
  case LIMINE_MEMMAP_ACPI_NVS:
    return "ACPI_NVS";
  case LIMINE_MEMMAP_BAD_MEMORY:
    return "BAD_MEMORY";
  case LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE:
    return "BOOTLOADER_RECLAIMABLE";
  case LIMINE_MEMMAP_EXECUTABLE_AND_MODULES:
    return "EXECUTABLE_AND_MODULES";
  case LIMINE_MEMMAP_FRAMEBUFFER:
    return "FRAMEBUFFER";
  default:
    return "UNKNOWN";
  }
}

static void dump_memmap(void) {
  if (memmap_request.response == NULL || hhdm_request.response == NULL) {
    serial_write("CORTEX_OS: memmap/hhdm missing\n");
    return;
  }

  serial_write("HHDM offset: ");
  serial_write_hex(hhdm_request.response->offset);
  serial_write("\n");

  struct limine_memmap_response *mm = memmap_request.response;
  for (uint64_t i = 0; i < mm->entry_count; i++) {
    struct limine_memmap_entry *e = mm->entries[i];
    serial_write_hex(e->base);
    serial_write(" len ");
    serial_write_hex(e->length);
    serial_write(" ");
    serial_write(memmap_type_name(e->type));
    serial_write("\n");
  }
}

void kmain(void) {
  serial_init();
  serial_write("CORTEX OS: kernel entered via Limine\n");

  if (LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision) == false) {
    serial_write("CORTEX OS: unsupported Limine base revision\n");
    for (;;) {
      __asm__ volatile("hlt");
    }
  }

  gdt_init();
  serial_write("CORTEX OS: GDT loaded\n");

  idt_init();
  serial_write("CORTEX OS: IDT loaded (IRQ0 timer, IRQ1 keyboard)\n");

  // dump memory map to console
  dump_memmap();

  // pmm init
  if (memmap_request.response != NULL && hhdm_request.response != NULL) {
    pmm_init(memmap_request.response, hhdm_request.response->offset);
  }

  /* Make sure PIT channel 0 is running at the classic ~18.2 Hz. */
  outb(0x43, 0x36);
  outb(0x40, 0x00);
  outb(0x40, 0x00);

  if (framebuffer_request.response == NULL ||
      framebuffer_request.response->framebuffer_count < 1) {
    serial_write("CORTEX OS: no framebuffer available\n");
    for (;;) {
      __asm__ volatile("hlt");
    }
  }

  fb = framebuffer_request.response->framebuffers[0];

  const uint32_t black = 0x000000;
  const uint32_t red = 0xFF0000;

  fb_fill(black);

  uint32_t scale = (uint32_t)(fb->width / 150);
  if (scale < 3) {
    scale = 3;
  }

  const char *title = "CORTEX OS";
  uint64_t title_w = 9 * 10 * scale - 2 * scale;
  uint64_t title_h = 8 * scale;
  uint64_t tx = (fb->width - title_w) / 2;
  uint64_t ty = fb->height / 2 - title_h / 2 - fb->height / 20;

  /* Heavy brutalist rule above the wordmark. */
  fb_fill_rect(tx - 4 * scale, ty - 3 * scale, title_w + 8 * scale,
               3 * (scale / 3 + 1), red);

  fb_title(title, tx, ty, scale, red);

  /* Segmented bar / barcode beneath the wordmark. */
  uint64_t bar_y = ty + title_h + 2 * scale;
  fb_fill_rect(tx, bar_y, title_w, scale / 2 + 1, red);

  static const uint8_t barcode[18] = {2,  7, 3, 11, 4, 2, 8,  3, 5,
                                      13, 3, 6, 2,  9, 4, 12, 3, 6};
  uint64_t bx = tx;
  for (uint32_t i = 0; i < 18 && bx < tx + title_w; i++) {
    uint64_t bw = (uint64_t)barcode[i] * scale / 3;
    uint64_t bh = (uint64_t)(1 + (i % 3)) * scale;
    fb_fill_rect(bx, bar_y + scale, bw, bh, red);
    bx += bw + scale;
  }

  /* Corner brackets: intentionally chunky and asymmetric. */
  uint64_t margin = 2 * scale;
  uint64_t arm = 6 * scale;
  uint64_t thick = scale / 2 + 1;

  fb_fill_rect(margin, margin, arm, thick, red);
  fb_fill_rect(margin, margin, thick, arm, red);

  fb_fill_rect(fb->width - margin - arm, margin, arm, thick, red);
  fb_fill_rect(fb->width - margin - thick, margin, thick, arm, red);

  fb_fill_rect(margin, fb->height - margin - thick, arm, thick, red);
  fb_fill_rect(margin, fb->height - margin - arm, thick, arm, red);

  fb_fill_rect(fb->width - margin - arm, fb->height - margin - thick, arm,
               thick, red);
  fb_fill_rect(fb->width - margin - thick, fb->height - margin - arm, thick,
               arm, red);

  /* CRT scanlines carve black through everything. */
  for (uint64_t y = 0; y < fb->height; y += 3) {
    fb_fill_rect(0, y, fb->width, 1, black);
  }

  serial_write("CORTEX OS: framebuffer console ready\n");

  /* Sanity-check that the remapped PIC timer reaches our IDT. */
  uint64_t start = timer_ticks();
  for (uint64_t spins = 0; spins < 200000000 && timer_ticks() == start;
       spins++) {
  }
  if (timer_ticks() != start) {
    serial_write("CORTEX OS: timer IRQ active\n");
  } else {
    serial_write("CORTEX OS: warning: no timer IRQ observed\n");
  }

  for (;;) {
    __asm__ volatile("hlt");
  }
}
