#include "font8x8.h"
#include "gdt.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "limine.h"
#include "pmm.h"
#include "serial.h"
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

__attribute__((used, section(".limine_requests"))) static volatile struct
    limine_executable_address_request exec_addr_request = {
        .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID,
        .revision = 0,
        .response = NULL,
};

__attribute__((used,
               section(".limine_requests_end_marker"))) static volatile uint64_t
    limine_requests_end_marker[] = LIMINE_REQUESTS_END_MARKER;

/* ---- User-program support ---------------------------------------------- */

/* When set, the first user program runs automatically at boot (before the
 * shell), so the test can be verified headless over serial. */
#define USER_SELFTEST 1
extern char user_hello_start[];
extern char user_hello_end[];
extern char user_badread_start[];
extern char user_badread_end[];
void run_user_program(uint64_t entry_rip);

/* The user program blob is copied from user_prog_start to user_prog_end.
 * The caller sets these before calling run_user_program(). */
static const char *user_prog_start;
static const char *user_prog_end;

/* HHDM offset, captured from Limine before the CR3 switch.  Used by
 * run_user_program() to copy the user blob into a mapped page. */
static uint64_t g_hhdm_offset;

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

  fb_fill_rect(con_x0, con_y0, con_cols * CON_CELL_W, con_rows * CON_CELL_H,
               con_bg);
  con_col = 0;
  con_row = 0;
}

static void console_backspace(void) {
  if (con_cols == 0 || con_rows == 0) {
    return;
  }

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
    console_write("  HELP   THIS LIST\n");
    console_write("  CLEAR  CLEAR THE SCREEN\n");
    console_write("  MEM    SHOW FREE PMM FRAMES\n");
    console_write("  TICKS  SHOW PIT TICKS\n");
    console_write("  ECHO   PRINT TEXT\n");
    console_write("  HALT   STOP THE PROCESSOR\n");
    console_write("  RUN    RUN THE RING 3 PROGRAM\n");
  } else if (line_equals("clear")) {
    console_clear();
  } else if (line_equals("mem")) {
    console_write("PMM FREE FRAMES: ");
    console_write_hex(pmm_free_count());
    console_write("\n");
  } else if (line_equals("ticks")) {
    console_write("PIT TICKS: ");
    console_write_hex(timer_ticks());
    console_write("\n");
  } else if (line_starts_with("echo ")) {
    console_write(input_line + 5);
    console_write("\n");
  } else if (line_equals("halt")) {
    console_halt();
  } else if (line_equals("run")) {
user_prog_start = user_hello_start;
    user_prog_end = user_hello_end;
    run_user_program(0x400000);
    console_write("USER: program finished\n");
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
}

/* ---- run_user_program -------------------------------------------------- */

/*
 * Create a user address space, map the user_hello program at 0x400000 and a
 * user stack just below 0x0000800000000000, then enter ring 3 via IRETQ.
 * When the program exits or faults, CR3 is switched back to the kernel
 * PML4, the user address space is destroyed, and this function returns to
 * its caller (the shell).
 */
void run_user_program(uint64_t entry_rip) {
  uint64_t before = pmm_free_count();

  /* Create a new address space (shallow-copies the kernel half of the
   * current PML4). */
  uint64_t user_pml4 = vmm_create_address_space();
  if (user_pml4 == 0) {
    serial_write("USER: failed to create address space\n");
    return;
  }

  /* Map the code page at 0x400000: user, read+execute (not writable). */
  uint64_t code_frame = pmm_alloc_frame();
  if (code_frame == 0) {
    serial_write("USER: out of memory (code)\n");
    vmm_destroy_address_space(user_pml4);
    return;
  }

  /* Copy the user program blob through the HHDM.  The blob is the
   * contiguous region from user_prog_start to user_prog_end in the
   * kernel's memory (set by the caller). */
  uint64_t blob_size = (uint64_t)user_prog_end - (uint64_t)user_prog_start;
  for (uint64_t i = 0; i < blob_size; i++) {
    *(volatile uint8_t *)(g_hhdm_offset + code_frame + i) =
        ((volatile uint8_t *)user_prog_start)[i];
  }

  if (vmm_map_user_in(user_pml4, 0x400000, code_frame,
                      PTE_PRESENT | PTE_USER) != VMM_OK) {
    serial_write("USER: failed to map code page\n");
    vmm_destroy_address_space(user_pml4);
    return;
  }

  /* Map the user stack just below the user-space limit. */
  uint64_t stack_top = USER_VMA_LIMIT - PAGE_SIZE;
  uint64_t stack_frame = pmm_alloc_frame();
  if (stack_frame == 0) {
    serial_write("USER: out of memory (stack)\n");
    vmm_destroy_address_space(user_pml4);
    return;
  }

  if (vmm_map_user_in(user_pml4, stack_top, stack_frame,
                      PTE_PRESENT | PTE_WRITABLE | PTE_USER) != VMM_OK) {
    serial_write("USER: failed to map stack\n");
    vmm_destroy_address_space(user_pml4);
    return;
  }

  /* Set TSS rsp0 to the kernel stack. */
  {
    struct tss *tss = gdt_get_tss();
    tss->rsp0 = gdt_get_rsp0_top();
  }

  /* Save current RSP for enter_ring3. */
  uint64_t kernel_rsp;
  __asm__ volatile("mov %%rsp, %0" : "=r"(kernel_rsp));

  enter_ring3(user_pml4, stack_top, entry_rip, kernel_rsp);

  /* Clean up: destroy the address space (frees all user pages). */
  vmm_destroy_address_space(user_pml4);

  uint64_t after = pmm_free_count();
  serial_write("USER: free frames after: ");
  serial_write_hex(after);
  serial_write("\n");

  if (before == after) {
    serial_write("USER: no leaked frames\n");
  } else {
    serial_write("USER: WARNING: frame count changed\n");
  }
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
  uint64_t phys_base = exec_addr_request.response->physical_base;
  uint64_t virt_base = exec_addr_request.response->virtual_base;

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
  uint64_t pml4 = vmm_kernel_init(hhdm_offset,
                                  memmap_request.response,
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
    serial_write_hex(
        *(volatile uint64_t *)(frame + hhdm_offset));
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
    uint64_t kmain_phys_expected =
        phys_base + (kmain_virt - virt_base);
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
  serial_write("CORTEX_OS: running user selftest\n");
  user_prog_start = user_hello_start;
  user_prog_end = user_hello_end;
  run_user_program(0x400000);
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
    __asm__ volatile("hlt");
  }
}
