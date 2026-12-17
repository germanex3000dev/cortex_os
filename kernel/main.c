#include "console.h"
#include "elf.h"
#include "font8x8.h"
#include "gdt.h"
#include "idt.h"
#include "initrd.h"
#include "io.h"
#include "keyboard.h"
#include "kmalloc.h"
#include "limine.h"
#include "memtest.h"
#include "pmm.h"
#include "process.h"
#include "serial.h"
#include "slab.h"
#include "syscall.h"
#include "vmm.h"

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
    section(".limine_requests"))) static volatile struct limine_module_request
    module_request = {
        .id = LIMINE_MODULE_REQUEST_ID,
        .revision = 0,
        /* .response is filled in by the Limine bootloader after handoff. */
    };

__attribute__((
    used,
    section(
        ".limine_requests"))) static volatile struct limine_framebuffer_request
    framebuffer_request = {
        .id = LIMINE_FRAMEBUFFER_REQUEST_ID,
        .revision = 0,
        /* .response is filled in by the Limine bootloader after handoff. */
    };

__attribute__((
    used,
    section(".limine_requests"))) static volatile struct limine_memmap_request
    memmap_request = {
        .id = LIMINE_MEMMAP_REQUEST_ID,
        .revision = 0,
        /* .response is filled in by the Limine bootloader after handoff. */
    };

__attribute__((
    used,
    section(".limine_requests"))) static volatile struct limine_hhdm_request
    hhdm_request = {
        .id = LIMINE_HHDM_REQUEST_ID,
        .revision = 0,
        /* .response is filled in by the Limine bootloader after handoff. */
    };

__attribute__((used, section(".limine_requests"))) static volatile struct
    limine_executable_address_request exec_addr_request = {
        .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
        .revision = 0,
        /* .response is filled in by the Limine bootloader after handoff. */
    };

__attribute__((used,
               section(".limine_requests_end_marker"))) static volatile uint64_t
    limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

/* ---- Program loading ---------------------------------------------------- */

/* When set, an ELF program from the initrd (/bin/hello) runs automatically
 * at boot (before the shell), so the loader can be verified headless over
 * serial. */
#define USER_SELFTEST 1

/* HHDM offset, captured from Limine before the CR3 switch.  Used by
 * run_program() to zero frames and copy program data into mapped pages. */
static uint64_t g_hhdm_offset;

/* Active user PML4. Kept in .data (not on the stack) because the syscall
 * exit path re-enables interrupts while the shell's stack frame is still
 * active - an IRQ could otherwise overwrite stack locals. */
static uint64_t g_user_pml4;

/* Zero a physical frame through the HHDM. */
static void zero_frame(uint64_t phys, uint64_t hhdm) {
  uint8_t *p = (uint8_t *)(hhdm + phys);
  for (uint64_t i = 0; i < PAGE_SIZE; i++) {
    p[i] = 0;
  }
}

/* Forward declaration: run_program is defined after console_execute. */
static void run_program(int argc, char **argv);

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

static uint32_t fb_getpixel(uint64_t x, uint64_t y) {
  if (fb == NULL || x >= fb->width || y >= fb->height) {
    return 0;
  }

  uint8_t *row = (uint8_t *)fb->address + y * fb->pitch;

  switch (fb->bpp) {
  case 32:
    return ((uint32_t *)row)[x] & 0xFFFFFF;
  case 24: {
    uint8_t *p = row + x * 3;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
  }
  case 16: {
    uint16_t value = ((uint16_t *)row)[x];
    uint32_t r = (uint32_t)((value >> 11) & 0x1F);
    uint32_t g = (uint32_t)((value >> 5) & 0x3F);
    uint32_t b = (uint32_t)(value & 0x1F);
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
  }
  default:
    return 0;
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

/* ---- Framebuffer text console ------------------------------------------ */

#define CON_SCALE 2u
#define CON_CELL_W (9u * CON_SCALE)
#define CON_CELL_H (10u * CON_SCALE)

static uint64_t con_x0;
static uint64_t con_y0;
static uint64_t con_cols;
static uint64_t con_rows;
static uint64_t con_col;
static uint64_t con_row;
static uint32_t con_fg;
static uint32_t con_bg;

static void console_init(uint64_t x, uint64_t y, uint64_t width,
                         uint64_t height, uint32_t fg, uint32_t bg) {
  con_x0 = x;
  con_y0 = y;
  con_cols = 0;
  con_rows = 0;
  con_col = 0;
  con_row = 0;
  con_fg = fg;
  con_bg = bg;

  if (fb == NULL || x >= fb->width || y >= fb->height) {
    return;
  }

  if (width > fb->width - x) {
    width = fb->width - x;
  }
  if (height > fb->height - y) {
    height = fb->height - y;
  }

  con_cols = width / CON_CELL_W;
  con_rows = height / CON_CELL_H;

  fb_fill_rect(x, y, con_cols * CON_CELL_W, con_rows * CON_CELL_H, bg);
}

static void fb_char(char c, uint64_t px, uint64_t py, uint32_t fg,
                    uint32_t bg) {
  unsigned char uc = (unsigned char)c;
  if (uc < 32 || uc > 126) {
    uc = '?';
  }

  fb_fill_rect(px, py, CON_CELL_W, CON_CELL_H, bg);

  for (uint32_t row = 0; row < 8; row++) {
    uint8_t bits = font8x8_basic[uc][row];
    for (uint32_t col = 0; col < 8; col++) {
      if ((bits & (1u << col)) != 0) {
        fb_fill_rect(px + col * CON_SCALE, py + row * CON_SCALE, CON_SCALE,
                     CON_SCALE, fg);
      }
    }
  }
}

/* ---- Blinking text cursor ------------------------------------------------ */

/* The shell's write position is con_col/con_row.  Every operation that moves
 * it or repaints a cell hides the cursor first, so whenever the cursor is
 * drawn it sits exactly where the next character will be printed. */
#define CURSOR_BLINK_TICKS 9u /* ~0.5 s at the ~18.2 Hz PIT rate */

static bool cursor_enabled;
static bool cursor_drawn;
static uint64_t cursor_last_tick;

static void cursor_hide(void) {
  if (!cursor_drawn) {
    return;
  }

  fb_fill_rect(con_x0 + con_col * CON_CELL_W, con_y0 + con_row * CON_CELL_H,
               CON_CELL_W, CON_CELL_H, con_bg);
  cursor_drawn = false;
}

static void cursor_show(void) {
  if (!cursor_enabled || cursor_drawn || con_cols == 0 || con_rows == 0) {
    return;
  }

  /* Solid block inset one pixel so it reads as a caret on the glyph grid. */
  fb_fill_rect(con_x0 + con_col * CON_CELL_W + CON_SCALE,
               con_y0 + con_row * CON_CELL_H + CON_SCALE,
               CON_CELL_W - 2 * CON_SCALE, CON_CELL_H - 2 * CON_SCALE, con_fg);
  cursor_drawn = true;
  cursor_last_tick = timer_ticks();
}

/* Called once per main-loop iteration; flips the cursor roughly twice a
 * second while the shell is idle.  Typing resets the phase via cursor_show. */
static void cursor_blink(void) {
  if (!cursor_enabled) {
    return;
  }

  uint64_t now = timer_ticks();
  if (now - cursor_last_tick < CURSOR_BLINK_TICKS) {
    return;
  }

  cursor_last_tick = now;
  if (cursor_drawn) {
    cursor_hide();
  } else {
    cursor_show();
  }
}

static void console_scroll(void) {
  if (con_cols == 0 || con_rows == 0) {
    return;
  }

  uint64_t width = con_cols * CON_CELL_W;
  uint64_t height = (con_rows - 1) * CON_CELL_H;

  for (uint64_t y = 0; y < height; y++) {
    for (uint64_t x = 0; x < width; x++) {
      fb_putpixel(con_x0 + x, con_y0 + y,
                  fb_getpixel(con_x0 + x, con_y0 + y + CON_CELL_H));
    }
  }

  fb_fill_rect(con_x0, con_y0 + height, width, CON_CELL_H, con_bg);
  con_row = con_rows - 1;
}

static void console_putc(char c) {
  if (con_cols == 0 || con_rows == 0) {
    return;
  }

  cursor_hide();

  if (c == '\n') {
    con_col = 0;
    con_row++;
  } else if (c == '\r') {
    con_col = 0;
  } else if (c == '\t') {
    for (uint32_t i = 0; i < 4; i++) {
      console_putc(' ');
    }
    return;
  } else {
    if (con_row >= con_rows) {
      console_scroll();
    }

    fb_char(c, con_x0 + con_col * CON_CELL_W, con_y0 + con_row * CON_CELL_H,
            con_fg, con_bg);

    con_col++;
    if (con_col >= con_cols) {
      con_col = 0;
      con_row++;
    }
  }

  if (con_row >= con_rows) {
    console_scroll();
  }
}

static void console_write(const char *s) {
  while (*s != '\0') {
    console_putc(*s++);
  }
}

static void console_write_hex(uint64_t value) {
  static const char digits[] = "0123456789ABCDEF";

  console_write("0x");
  for (int shift = 60; shift >= 0; shift -= 4) {
    console_putc(digits[(value >> shift) & 0xF]);
  }
}

static void console_clear(void) {
  if (con_cols == 0 || con_rows == 0) {
    return;
  }

  cursor_hide();

  fb_fill_rect(con_x0, con_y0, con_cols * CON_CELL_W, con_rows * CON_CELL_H,
               con_bg);
  con_col = 0;
  con_row = 0;
}

void console_backspace(void) {
  if (con_cols == 0 || con_rows == 0) {
    return;
  }

  cursor_hide();

  if (con_col == 0) {
    if (con_row == 0) {
      return;
    }
    con_row--;
    con_col = con_cols - 1;
  } else {
    con_col--;
  }

  fb_char(' ', con_x0 + con_col * CON_CELL_W, con_y0 + con_row * CON_CELL_H,
          con_fg, con_bg);
}

/* Write one character to the framebuffer console and the serial port.
 * Declared in console.h; used by the syscall dispatcher so output from user
 * programs shows up on screen as well as over serial. */
void kputchar(char c) {
  console_putc(c);
  serial_putc(c);
}

#define CON_INPUT_MAX 128

static char input_line[CON_INPUT_MAX];
static uint64_t input_len;

static char ascii_lower(char c) {
  if (c >= 'A' && c <= 'Z') {
    return (char)(c - 'A' + 'a');
  }
  return c;
}

static bool line_equals(const char *word) {
  uint64_t i = 0;

  while (input_line[i] != '\0' && word[i] != '\0') {
    if (ascii_lower(input_line[i]) != word[i]) {
      return false;
    }
    i++;
  }

  return input_line[i] == '\0' && word[i] == '\0';
}

static bool line_starts_with(const char *prefix) {
  uint64_t i = 0;

  while (prefix[i] != '\0') {
    if (input_line[i] == '\0' || ascii_lower(input_line[i]) != prefix[i]) {
      return false;
    }
    i++;
  }

  return true;
}

static void console_halt(void) {
  cursor_enabled = false;
  cursor_hide();
  console_write("SYSTEM HALTED.\n");
  for (;;) {
    __asm__ volatile("cli; hlt");
  }
}

static void console_execute(void) {
  input_line[input_len] = '\0';

  if (input_len == 0) {
    return;
  }

  if (line_equals("help")) {
    console_write("COMMANDS\n");
    console_write("  HELP        THIS LIST\n");
    console_write("  CLEAR       CLEAR THE SCREEN\n");
    console_write("  MEM         SHOW FREE PMM FRAMES\n");
    console_write("  TICKS       SHOW PIT TICKS\n");
    console_write("  ECHO        PRINT TEXT\n");
    console_write("  HALT        STOP THE PROCESSOR\n");
    console_write("  LS          LIST INITRD FILES\n");
    console_write("  CAT <PATH>  PRINT AN INITRD FILE\n");
    console_write("  RUN <PATH>  RUN AN ELF PROGRAM FROM THE INITRD\n");
    console_write("  MEMTEST     RUN KERNEL MEMORY SELF-TESTS\n");
    console_write("\nEXAMPLES\n");
    console_write("  LS\n");
    console_write("  CAT /HELLO.TXT\n");
    console_write("  RUN /BIN/HELLO\n");
    console_write("  RUN /BIN/CAT /HELLO.TXT\n");
  } else if (line_equals("clear")) {
    console_clear();
  } else if (line_equals("mem")) {
    console_write("PMM FRAMES TOTAL: ");
    console_write_hex(pmm_total_frames());
    console_write("\nPMM FRAMES USED: ");
    console_write_hex(pmm_used_frames());
    console_write("\nPMM FRAMES FREE: ");
    console_write_hex(pmm_free_count());
    console_write("\nHEAP PAGES: ");
    console_write_hex(kmalloc_pages());
    console_write("\nHEAP USED: ");
    console_write_hex(kmalloc_used());
    console_write("\nHEAP FREE: ");
    console_write_hex(kmalloc_free_bytes());
    console_write("\nSLAB PAGES: ");
    console_write_hex(slab_pages());
    console_write("\nSLAB IN USE: ");
    console_write_hex(slab_in_use());
    console_write("\n");
  } else if (line_equals("memtest")) {
    memtest_run();
  } else if (line_equals("ticks")) {
    console_write("PIT TICKS: ");
    console_write_hex(timer_ticks());
    console_write("\n");
  } else if (line_starts_with("echo ")) {
    console_write(input_line + 5);
    console_write("\n");
  } else if (line_equals("halt")) {
    console_halt();
  } else if (line_equals("ls")) {
    uint64_t count = initrd_count();
    if (count == 0) {
      console_write("INITRD EMPTY\n");
    }
    for (uint64_t i = 0; i < count; i++) {
      const struct initrd_file *f = initrd_at(i);
      console_write("/");
      console_write(f->path);
      console_write("  ");
      console_write_hex(f->size);
      console_write("\n");
    }
  } else if (line_starts_with("cat ")) {
    const char *path = input_line + 4;
    while (*path == ' ') {
      path++;
    }
    if (*path == '\0') {
      console_write("USAGE: CAT <PATH>\n");
    } else {
      const struct initrd_file *f = initrd_find(path);
      if (f == NULL) {
        console_write("NO SUCH FILE: ");
        console_write(path);
        console_write("\n");
      } else {
        /* Cap the dump so `cat`ting a binary cannot flood the console. */
        uint64_t limit = f->size > 1024 ? 1024 : f->size;
        for (uint64_t i = 0; i < limit; i++) {
          console_putc((char)f->data[i]);
        }
        if (limit < f->size) {
          console_write("\n... TRUNCATED ...\n");
        } else if (limit == 0 || f->data[limit - 1] != '\n') {
          console_write("\n");
        }
      }
    }
  } else if (line_starts_with("run")) {
    /* Split the rest of the line into argv.  command names were made
     * lowercase by ascii_lower(), but path arguments must keep their case,
     * so parse from the unmodified input_line. */
    char *argv[16];
    int argc = 0;
    char *p = input_line + 3;
    while (*p == ' ') {
      p++;
    }
    while (*p != '\0' && argc < 15) {
      argv[argc++] = p;
      while (*p != '\0' && *p != ' ') {
        p++;
      }
      if (*p != '\0') {
        *p++ = '\0';
      }
      while (*p == ' ') {
        p++;
      }
    }
    if (argc == 0) {
      console_write("USAGE: RUN <PATH> [ARGS...]  (E.G. RUN /BIN/HELLO)\n");
    } else {
      argv[argc] = NULL;
      run_program(argc, argv);
    }
  } else {
    console_write("UNKNOWN COMMAND: ");
    console_write(input_line);
    console_write("\nTYPE HELP FOR A LIST.\n");
  }
}

static void console_prompt(void) {
  input_len = 0;
  input_line[0] = '\0';
  console_write("> ");
  cursor_enabled = true;
  cursor_show();
}

static void console_input_char(char c) {
  if (c == '\n') {
    console_putc('\n');
    console_execute();
    console_prompt();
    return;
  }

  if (c == '\b' || c == 127) {
    if (input_len > 0) {
      input_len--;
      input_line[input_len] = '\0';
      console_backspace();
    }
    cursor_show();
    return;
  }

  if (c == '\t') {
    c = ' ';
  }

  if (c < 32 || c > 126) {
    return;
  }

  if (input_len + 1 < CON_INPUT_MAX) {
    input_line[input_len++] = c;
    input_line[input_len] = '\0';
    console_putc(c);
  }
  cursor_show();
}

/* ---- run_program -------------------------------------------------------- */

/* Load an ELF program from the initrd archive and run it in user mode.
 *
 * The initrd was extracted via initrd_init() during kmain() and lives
 * in memory reachable through HHDM for the kernel's entire lifetime.
 *
 * Caller must have captured g_hhdm_offset from the limine responses
 * before the CR3 switch (see the beginning of kmain()).
 *
 * On success this function never returns (the user program takes over).
 * On failure it prints a serial message and returns to the shell. */
/* Write `len` bytes into a user address space through the HHDM.  Used to
 * build the initial stack image (argc/argv/envp) before entering ring 3. */
static void write_user_memory(uint64_t pml4, uint64_t virt, const void *src,
                              uint64_t len, uint64_t hhdm) {
  const uint8_t *s = (const uint8_t *)src;
  uint64_t done = 0;
  while (done < len) {
    uint64_t v = virt + done;
    uint64_t page = v & ~(PAGE_SIZE - 1);
    uint64_t phys;
    uint64_t flags;
    if (vmm_translate_in(pml4, page, &phys, &flags) != VMM_OK) {
      break;
    }
    uint64_t in_page = v - page;
    uint64_t n = PAGE_SIZE - in_page;
    if (n > len - done) {
      n = len - done;
    }
    uint8_t *dst = (uint8_t *)(hhdm + phys + in_page);
    for (uint64_t i = 0; i < n; i++) {
      dst[i] = s[done + i];
    }
    done += n;
  }
}

static uint64_t cstr_len(const char *s) {
  uint64_t n = 0;
  while (s[n] != '\0') {
    n++;
  }
  return n;
}

/* Initial pages mapped for each user program's stack, and the maximum the
 * stack VMA may grow to on demand.  A guard page sits below the maximum. */
#define PROG_STACK_PAGES 16
#define PROG_STACK_MAX_PAGES 64

/* Load an ELF program from the initrd and run it in user mode with argc/argv.
 * The stack image is laid out as:
 *   [argc][argv[0..argc-1]][NULL][envp NULL][strings...]
 * with RSP pointing at argc on entry, as expected by programs/crt0.S. */
static void run_program(int argc, char **argv) {
  uint64_t before = pmm_free_count();
  const char *path = argv[0];

  const struct initrd_file *f = initrd_find(path);
  if (f == NULL) {
    serial_write("PROG: no such file in initrd: ");
    serial_write(path);
    serial_write("\n");
    console_prompt();
    return;
  }
  if (!elf_present(f->data, f->size)) {
    serial_write("PROG: not a valid ELF64 program\n");
    console_prompt();
    return;
  }

  g_user_pml4 = vmm_create_address_space();
  if (g_user_pml4 == 0) {
    serial_write("PROG: out of memory creating address space\n");
    console_prompt();
    return;
  }
  process_init(g_user_pml4);

  uint64_t entry_rip;
  if (elf_load(g_user_pml4, f->data, f->size, g_hhdm_offset, &entry_rip) != 0) {
    serial_write("PROG: ELF load failed\n");
    process_destroy();
    vmm_destroy_address_space(g_user_pml4);
    console_prompt();
    return;
  }

  /* Map the user stack: 16 zeroed pages just below USER_VMA_LIMIT.  A growable
   * VMA lets the page-fault handler extend it down to PROG_STACK_MAX_PAGES;
   * the page just below that limit is an unmapped guard page. */
  uint64_t stack_bottom = USER_VMA_LIMIT - PROG_STACK_PAGES * PAGE_SIZE;
  for (uint64_t i = 0; i < PROG_STACK_PAGES; i++) {
    if (!process_reserve_page()) {
      serial_write("PROG: page limit exceeded (stack)\n");
      process_destroy();
      vmm_destroy_address_space(g_user_pml4);
      console_prompt();
      return;
    }
    uint64_t frame = pmm_alloc_frame();
    if (frame == 0) {
      process_release_page();
      serial_write("PROG: out of memory (stack)\n");
      process_destroy();
      vmm_destroy_address_space(g_user_pml4);
      console_prompt();
      return;
    }
    zero_frame(frame, g_hhdm_offset);
    if (vmm_map_user_in(g_user_pml4, stack_bottom + i * PAGE_SIZE, frame,
                        PTE_PRESENT | PTE_WRITABLE | PTE_USER) != VMM_OK) {
      pmm_free_frame(frame);
      process_release_page();
      serial_write("PROG: failed to map stack\n");
      process_destroy();
      vmm_destroy_address_space(g_user_pml4);
      console_prompt();
      return;
    }
  }
  process_setup_stack(stack_bottom, USER_VMA_LIMIT,
                      USER_VMA_LIMIT - PROG_STACK_MAX_PAGES * PAGE_SIZE);

  /* Build the argc/argv/envp image in a heap buffer, then copy it to the
   * top of the user stack. */
  uint64_t str_bytes = 0;
  for (int i = 0; i < argc; i++) {
    str_bytes += cstr_len(argv[i]) + 1;
  }
  uint64_t ptr_slots = (uint64_t)argc + 2; /* argv[] + NULL + envp NULL */
  uint64_t header = 8 + ptr_slots * 8;
  uint64_t img_size = (header + str_bytes + 15) & ~15ULL;
  uint8_t *img = kzalloc(img_size);
  if (img == NULL) {
    serial_write("PROG: out of memory (argv image)\n");
    process_destroy();
    vmm_destroy_address_space(g_user_pml4);
    console_prompt();
    return;
  }

  *(uint64_t *)img = (uint64_t)argc;
  uint64_t user_rsp = USER_VMA_LIMIT - img_size;
  uint64_t user_strings = user_rsp + header;
  uint64_t soff = 0;
  for (int i = 0; i < argc; i++) {
    uint64_t len = cstr_len(argv[i]);
    ((uint64_t *)(img + 8))[i] = user_strings + soff;
    for (uint64_t j = 0; j < len; j++) {
      img[header + soff + j] = (uint8_t)argv[i][j];
    }
    img[header + soff + len] = 0;
    soff += len + 1;
  }
  ((uint64_t *)(img + 8))[argc] = 0;     /* argv[argc] = NULL */
  ((uint64_t *)(img + 8))[argc + 1] = 0; /* envp[0] = NULL */

  write_user_memory(g_user_pml4, user_rsp, img, img_size, g_hhdm_offset);
  kfree(img);

  /* Set TSS rsp0 to the kernel stack for ring-0 transitions. */
  struct tss *tss = gdt_get_tss();
  tss->rsp0 = gdt_get_rsp0_top();

  uint64_t kernel_rsp;
  __asm__ volatile("mov %%rsp, %0" : "=r"(kernel_rsp));

  user_exited = 0;
  user_exit_code = 0;

  serial_write("PROG: entering ring 3 at RIP ");
  serial_write_hex(entry_rip);
  serial_write(" argc ");
  serial_write_hex((uint64_t)argc);
  serial_write("\n");

  enter_ring3(g_user_pml4, user_rsp, entry_rip, kernel_rsp);

  /* The syscall exit path or a user fault returns here. */
  process_destroy();
  vmm_destroy_address_space(g_user_pml4);

  uint64_t after = pmm_free_count();
  serial_write("PROG: PMM frames free before/after: ");
  serial_write_hex(before);
  serial_write("/");
  serial_write_hex(after);
  serial_write("\n");

  if (user_exited) {
    serial_write("PROG: exited with code ");
    serial_write_hex(user_exit_code);
    serial_write("\n");
  } else {
    serial_write("PROG: killed by fault\n");
  }
  console_prompt();
}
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
  serial_write("CORTEX_OS: kernel entered via Limine\n");

  if (LIMINE_BASE_REVISION_SUPPORTED(limine_base_revision) == false) {
    serial_write("CORTEX_OS: unsupported Limine base revision\n");
    for (;;) {
      __asm__ volatile("hlt");
    }
  }

  gdt_init();
  serial_write("CORTEX_OS: GDT loaded\n");

  /* Set up TSS stack pointers (the stacks are allocated in gdt.c). */
  {
    struct tss *tss = gdt_get_tss();
    tss->rsp0 = gdt_get_rsp0_top();
    tss->ist1 = gdt_get_ist1_top();
    tss->iopb_offset = (uint16_t)sizeof(struct tss); /* no I/O bitmap */

    serial_write("TSS rsp0: ");
    serial_write_hex(tss->rsp0);
    serial_write("\nTSS ist1: ");
    serial_write_hex(tss->ist1);
    serial_write("\n");
  }

  keyboard_init();
  serial_write("CORTEX_OS: keyboard input ready\n");

  idt_init();
  serial_write("CORTEX_OS: IDT loaded (IRQ0 timer, IRQ1 keyboard)\n");

  // dump memory map to console
  dump_memmap();

  // pmm init
  if (memmap_request.response != NULL && hhdm_request.response != NULL) {
    pmm_init(memmap_request.response, hhdm_request.response->offset);
  }

  uint64_t a = pmm_alloc_frame();
  uint64_t b = pmm_alloc_frame();
  uint64_t c = pmm_alloc_frame();

  serial_write("PMM test a: ");
  serial_write_hex(a);
  serial_write("\n");
  serial_write("PMM test b: ");
  serial_write_hex(b);
  serial_write("\n");
  serial_write("PMM text c: ");
  serial_write_hex(c);
  serial_write("\n");

  pmm_free_frame(b);

  uint64_t d = pmm_alloc_frame();
  serial_write("PMM test d: ");
  serial_write_hex(d);
  serial_write("\n");
  serial_write("PMM free now: ");
  serial_write_hex(pmm_free_count());
  serial_write("\n");

  /* Capture everything we need from Limine's response structures while we
   * are still on Limine's page tables. After the CR3 switch those structures
   * are no longer guaranteed to be mapped (only the kernel image and the
   * HHDM are), so copy the values we need into locals. */
  uint64_t hhdm_offset = hhdm_request.response->offset;
  g_hhdm_offset = hhdm_offset;
  kmalloc_init(hhdm_offset);
  slab_init(hhdm_offset);
  uint64_t phys_base = exec_addr_request.response->physical_base;
  uint64_t virt_base = exec_addr_request.response->virtual_base;

  /* Read the Limine module response that contains the initrd data. */
  struct limine_module_response *mod_resp = module_request.response;
  if (mod_resp != NULL && mod_resp->module_count > 0) {
    /* The first module is the initrd archive (set by limine.conf).
     * struct limine_file->address is a physical address; add HHDM. */
    struct limine_file *mod_file =
        (struct limine_file *)mod_resp->modules[0];
    const void *mod_data = (const void *)mod_file->address;
    initrd_init(mod_data, mod_file->size);
    serial_write("INITRD: module loaded, ");
    serial_write_hex(mod_resp->module_count);
    serial_write(" module(s)\n");
  } else {
    initrd_init(NULL, 0);
    serial_write("INITRD: no module response\n");
  }

  /* Initialise the initramfs from the Limine module. The initrd data lives
   * in Limine-allocated memory (physical_base -> executable+modules area).
   * For now we allocate a temporary structure from the PMM; the real initrd
   * data will be extracted from the module path that limine.conf points to. */

  /* The framebuffer structure lives in Limine-allocated memory that is not
   * part of our new page tables. Copy it into kernel memory (.bss, which we
   * map ourselves) and point fb at the copy so the console keeps working
   * after the switch. fb->address is an HHDM virtual address and stays
   * translated through our HHDM mapping. */
  if (framebuffer_request.response == NULL ||
      framebuffer_request.response->framebuffer_count < 1) {
    serial_write("CORTEX_OS: no framebuffer available\n");
    for (;;) {
      __asm__ volatile("hlt");
    }
  }
  static struct limine_framebuffer fb_copy;
  fb_copy = *framebuffer_request.response->framebuffers[0];
  fb = &fb_copy;
  uint64_t fb_addr = (uint64_t)fb->address;

  /* Build the kernel's own page tables and switch to them. From here on the
   * kernel runs on its own PML4 instead of Limine's. */
  uint64_t pml4 = vmm_kernel_init(hhdm_offset, memmap_request.response,
                                  exec_addr_request.response);
  if (pml4 == 0) {
    serial_write("VMM: kernel PML4 initialization failed\n");
    for (;;) {
      __asm__ volatile("hlt");
    }
  }

  /* Read RSP while still on Limine's tables. The stack lives in
   * BOOTLOADER_RECLAIMABLE memory reached through the HHDM, which stays
   * mapped after the switch, so the stack remains valid. */
  uint64_t rsp;
  __asm__ volatile("mov %%rsp, %0" : "=r"(rsp));

  serial_write("current RSP: ");
  serial_write_hex(rsp);
  serial_write("\n");

  serial_write("section addresses: text ");
  serial_write_hex((uint64_t)__text_start);
  serial_write("-");
  serial_write_hex((uint64_t)__text_end);
  serial_write(" rodata ");
  serial_write_hex((uint64_t)__rodata_start);
  serial_write("-");
  serial_write_hex((uint64_t)__rodata_end);
  serial_write(" data ");
  serial_write_hex((uint64_t)__data_start);
  serial_write("-");
  serial_write_hex((uint64_t)__data_end);
  serial_write("\n");

  /* Switch to the kernel PML4 with interrupts disabled. CR3 holds the
   * physical address of the new PML4. The "memory" clobber tells the
   * compiler that the switch may invalidate every cached memory reference. */
  __asm__ volatile("cli");
  __asm__ volatile("mov %0, %%cr3" : : "r"(pml4) : "memory");
  __asm__ volatile("sti");

  serial_write("switched to kernel PML4\n");

  /* Remember the kernel PML4 so we can switch back after user programs. */
  kernel_pml4_phys = pml4;

  /* Initialize SYSCALL MSRs (EFER.SCE, STAR, LSTAR, SFMASK). */
  syscall_init();

  /* Re-run the existing tests on the new page tables. */
  uint64_t before = pmm_free_count();
  uint64_t frame = pmm_alloc_frame();
  uint64_t v = 0xFFFF900000000000ULL;

  if (vmm_map(v, frame, PTE_WRITABLE) != 0) {
    serial_write("map failed\n");
  } else {
    *(volatile uint64_t *)v = 0xCAFEBABE;
    serial_write("via virt: ");
    serial_write_hex(*(volatile uint64_t *)v);
    serial_write("\nvia HHDM: ");
    serial_write_hex(*(volatile uint64_t *)(frame + hhdm_offset));
    serial_write("\n");
    vmm_dump(v);

    /* Protection test: clear the WRITABLE bit and dump the walk to confirm
     * the leaf flag changed.  We don't attempt a write (kernel faults halt). */
    serial_write("protect (read-only): ");
    serial_write_hex((uint64_t)vmm_protect(v, PTE_PRESENT));
    serial_write("\n");
    serial_write("read after protect: ");
    serial_write_hex(*(volatile uint64_t *)v);
    serial_write("\n");
    vmm_dump(v);

    if (vmm_unmap(v) != VMM_OK) {
      serial_write("unmap failed\n");
    } else {
      serial_write("unmapped\n");
      vmm_dump(v);
    }
  }

  serial_write("frames used: ");
  serial_write_hex(before - pmm_free_count());
  serial_write("\n");

  vmm_dump((uint64_t)&kmain);

  /* Cross-check: the physical address of &kmain must equal
   * virt - virtual_base + physical_base. */
  {
    uint64_t kmain_virt = (uint64_t)&kmain;
    uint64_t kmain_phys_expected = phys_base + (kmain_virt - virt_base);
    serial_write("kmain virt: ");
    serial_write_hex(kmain_virt);
    serial_write(" expected phys: ");
    serial_write_hex(kmain_phys_expected);
    serial_write("\n");
  }

  vmm_dump(hhdm_offset + 0x10000);

  /* Dump the framebuffer address: it is an HHDM virtual address and must
   * remain translated after the switch. */
  vmm_dump(fb_addr);

  /* Make sure PIT channel 0 is running at the classic ~18.2 Hz. */
  outb(0x43, 0x36);
  outb(0x40, 0x00);
  outb(0x40, 0x00);

  const uint32_t black = 0x000000;
  const uint32_t red = 0xFF0000;

  fb_fill(black);

  uint32_t scale = (uint32_t)(fb->width / 150);
  if (scale < 3) {
    scale = 3;
  }

  const char *title = "CORTEX_OS";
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

  serial_write("CORTEX_OS: boot screen ready\n");

  /*
   * Leave the splash on screen for about two seconds. The PIT runs at
   * ~18.2 Hz, so 36 ticks is just under two seconds. The spin bound keeps the
   * kernel from hanging forever if the timer interrupt is broken.
   */
  const uint64_t splash_ticks = 36;
  uint64_t splash_start = timer_ticks();
  uint64_t elapsed = 0;

  for (uint64_t spins = 0; spins < 400000000; spins++) {
    elapsed = timer_ticks() - splash_start;
    if (elapsed >= splash_ticks) {
      break;
    }
    __asm__ volatile("pause");
  }

  bool timer_ok = timer_ticks() != splash_start;

  if (timer_ok) {
    serial_write("CORTEX_OS: timer IRQ active\n");
  } else {
    serial_write("CORTEX_OS: warning: no timer IRQ observed\n");
  }

  /* Replace the splash with a full-screen text console. */
  fb_fill(black);

  uint64_t con_margin = 2 * scale;
  uint64_t con_x = con_margin;
  uint64_t con_y = con_margin;
  uint64_t con_w = fb->width > 2 * con_margin ? fb->width - 2 * con_margin : 0;
  uint64_t con_h =
      fb->height > 2 * con_margin ? fb->height - 2 * con_margin : 0;

  console_init(con_x, con_y, con_w, con_h, red, black);

  console_write("CORTEX_OS // SYSTEM CONSOLE\n");
  console_write("============================\n\n");
  console_write("BOOT COMPLETE\n\n");
  console_write("GDT ........... OK\n");
  console_write("IDT ........... OK\n");
  console_write("SERIAL ........ COM1 38400 8N1\n");
  console_write("KEYBOARD ...... IRQ1\n");
  console_write("TIMER ......... ");
  console_write(timer_ok ? "ACTIVE\n" : "TIMEOUT\n");
  console_write("\nPMM ALLOC A ... ");
  console_write_hex(a);
  console_write("\nPMM ALLOC B ... ");
  console_write_hex(b);
  console_write("\nPMM ALLOC C ... ");
  console_write_hex(c);
  console_write("\nPMM REUSE D ... ");
  console_write_hex(d);
  console_write("\nPMM FREE ...... ");
  console_write_hex(pmm_free_count());
  console_write("\n\nSYSTEM READY\n");
  console_write("TYPE HELP FOR COMMANDS.\n\n");
  console_prompt();

  serial_write("CORTEX_OS: framebuffer console ready\n");

#if USER_SELFTEST
  serial_write("CORTEX_OS: running user selftest via initrd ELF loader\n");
  char *selftest_argv[] = {(char *)"/bin/hello", NULL};
  run_program(1, selftest_argv);
#endif

  for (;;) {
    char c;
    /* Poll the PS/2 keyboard first, then the serial port (for headless
     * testing — we can type commands via the serial console). */
    while (keyboard_getchar(&c)) {
      console_input_char(c);
    }
    serial_poll();
    while (serial_getchar(&c)) {
      console_input_char(c);
    }
    cursor_blink();
    __asm__ volatile("hlt");
  }
}
