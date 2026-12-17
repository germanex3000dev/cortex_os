/* monitor: live resource monitor for CORTEX_OS.
 *
 * Uses only the existing syscall ABI (sysinfo, getchar, write), so the kernel
 * and the program-loading system need no changes.  Run it from the shell with:
 *
 *   run /bin/monitor
 *
 * While it is running, H toggles between the detailed view and a compact HUD
 * view; any other key quits back to the shell.  Frames are repainted in place
 * instead of scrolled, so the display never creeps down the screen. */
#include "sys.h"

#define REFRESH_TICKS 9u  /* ~0.5 s at the ~18.2 Hz PIT rate */
#define FRAME_LINES   9u  /* fixed height of both views */
#define LINE_WIDTH    24u /* fits even a modest 640x480 console */

enum view_mode { VIEW_FULL, VIEW_HUD };

/* putchar (syscall 1) is the single-character path; the kernel intercepts
 * backspace there, while write(2) is the buffer path used for whole lines. */
static void write_char(char c) { sys_putchar(c); }

/* The console has no cursor-positioning or clear-screen syscall.  Backspace at
 * column 0 steps up one row, and CR returns to column 0, so a pair of them
 * walks back to the top of the previous frame regardless of console width. */
static void move_to_frame_top(void) {
  for (uint64_t row = 0; row < FRAME_LINES; row++) {
    write_char('\b');
    write_char('\r');
  }
}

struct line_builder {
  char buf[LINE_WIDTH];
  uint64_t len;
};

static void lb_str(struct line_builder *b, const char *s) {
  while (*s != '\0' && b->len < LINE_WIDTH) {
    b->buf[b->len++] = *s++;
  }
}

static void lb_num(struct line_builder *b, uint64_t v) {
  char digits[24];
  int n = 0;
  if (v == 0) {
    digits[n++] = '0';
  }
  while (v != 0) {
    digits[n++] = (char)('0' + v % 10);
    v /= 10;
  }
  while (n > 0 && b->len < LINE_WIDTH) {
    b->buf[b->len++] = digits[--n];
  }
}

static void lb_pct(struct line_builder *b, uint64_t part, uint64_t total) {
  lb_num(b, total == 0 ? 0 : (part * 100) / total);
  lb_str(b, "%");
}

/* Pad to a fixed width so a new frame completely covers the previous one. */
static void lb_flush(struct line_builder *b) {
  while (b->len < LINE_WIDTH) {
    b->buf[b->len++] = ' ';
  }
  sys_write(b->buf, LINE_WIDTH);
  write_char('\n');
  b->len = 0;
}

static void draw_full(const struct cortex_sysinfo *info) {
  uint64_t used = info->frames_total - info->frames_free;
  struct line_builder b = {.len = 0};

  lb_str(&b, "CORTEX_OS RESOURCE MON");
  lb_flush(&b);

  lb_str(&b, "UPTIME ");
  lb_num(&b, info->ticks / 18);
  lb_str(&b, "s TICKS ");
  lb_num(&b, info->ticks);
  lb_flush(&b);

  lb_str(&b, "MEM ");
  lb_num(&b, used);
  lb_str(&b, "/");
  lb_num(&b, info->frames_total);
  lb_str(&b, " ");
  lb_pct(&b, used, info->frames_total);
  lb_flush(&b);

  lb_str(&b, "FREE ");
  lb_num(&b, info->frames_free);
  lb_str(&b, " FRAMES");
  lb_flush(&b);

  lb_str(&b, "HEAP USED ");
  lb_num(&b, info->heap_used);
  lb_str(&b, " FREE ");
  lb_num(&b, info->heap_free);
  lb_flush(&b);

  lb_str(&b, "PROC PAGES ");
  lb_num(&b, info->proc_pages);
  lb_str(&b, "/");
  lb_num(&b, info->proc_page_limit);
  lb_flush(&b);

  lb_str(&b, "KERNEL ");
  lb_str(&b, info->kernel);
  lb_flush(&b);

  lb_str(&b, "CPU ");
  lb_str(&b, info->cpu);
  lb_flush(&b);

  lb_str(&b, "H HUD  ANY KEY EXIT");
  lb_flush(&b);
}

static void draw_hud(const struct cortex_sysinfo *info) {
  uint64_t used = info->frames_total - info->frames_free;
  struct line_builder b = {.len = 0};

  lb_str(&b, "MEM ");
  lb_num(&b, used);
  lb_str(&b, "/");
  lb_num(&b, info->frames_total);
  lb_str(&b, " ");
  lb_pct(&b, used, info->frames_total);
  lb_flush(&b);

  lb_str(&b, "HEAP ");
  lb_num(&b, info->heap_used);
  lb_str(&b, "/");
  lb_num(&b, info->heap_free);
  lb_str(&b, " P ");
  lb_num(&b, info->proc_pages);
  lb_flush(&b);

  lb_str(&b, "UP ");
  lb_num(&b, info->ticks / 18);
  lb_str(&b, "s H FULL  Q EXIT");
  lb_flush(&b);

  /* Keep the frame height constant so toggling views stays in place. */
  for (uint64_t line = 3; line < FRAME_LINES; line++) {
    lb_flush(&b);
  }
}

int main(int argc, char **argv) {
  (void)argc;
  (void)argv;

  int mode = VIEW_FULL;
  int first = 1;
  int anchored = 0;
  uint64_t last = 0;

  for (;;) {
    long key = sys_getchar();
    if (key != -1) {
      if (key == 'h' || key == 'H') {
        mode = mode == VIEW_FULL ? VIEW_HUD : VIEW_FULL;
        first = 1; /* repaint immediately with the new layout */
      } else {
        break;
      }
    }

    struct cortex_sysinfo info;
    if (sys_sysinfo(&info) != 0) {
      sys_puts("monitor: sysinfo failed\n");
      return 1;
    }

    if (first || info.ticks - last >= REFRESH_TICKS) {
      first = 0;
      last = info.ticks;
      if (anchored) {
        move_to_frame_top();
      }
      if (mode == VIEW_FULL) {
        draw_full(&info);
      } else {
        draw_hud(&info);
      }
      anchored = 1;
    }
  }

  return 0;
}
