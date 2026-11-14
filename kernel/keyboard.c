#include "keyboard.h"

#define KEY_QUEUE_SIZE 128

/* PS/2 set 1 scancodes, without the release bit. */
static const char keymap[128] = {
    [0x01] = 27,   [0x02] = '1',  [0x03] = '2',  [0x04] = '3',
    [0x05] = '4',  [0x06] = '5',  [0x07] = '6',  [0x08] = '7',
    [0x09] = '8',  [0x0A] = '9',  [0x0B] = '0',  [0x0C] = '-',
    [0x0D] = '=',  [0x0E] = '\b', [0x0F] = '\t', [0x10] = 'q',
    [0x11] = 'w',  [0x12] = 'e',  [0x13] = 'r',  [0x14] = 't',
    [0x15] = 'y',  [0x16] = 'u',  [0x17] = 'i',  [0x18] = 'o',
    [0x19] = 'p',  [0x1A] = '[',  [0x1B] = ']',  [0x1C] = '\n',
    [0x1E] = 'a',  [0x1F] = 's',  [0x20] = 'd',  [0x21] = 'f',
    [0x22] = 'g',  [0x23] = 'h',  [0x24] = 'j',  [0x25] = 'k',
    [0x26] = 'l',  [0x27] = ';',  [0x28] = '\'', [0x29] = '`',
    [0x2B] = '\\', [0x2C] = 'z',  [0x2D] = 'x',  [0x2E] = 'c',
    [0x2F] = 'v',  [0x30] = 'b',  [0x31] = 'n',  [0x32] = 'm',
    [0x33] = ',',  [0x34] = '.',  [0x35] = '/',  [0x39] = ' ',
};

static const char shift_keymap[128] = {
    [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%', [0x07] = '^', [0x08] = '&', [0x09] = '*',
    [0x0A] = '(', [0x0B] = ')', [0x0C] = '_', [0x0D] = '+',
    [0x1A] = '{', [0x1B] = '}', [0x27] = ':', [0x28] = '"',
    [0x29] = '~', [0x2B] = '|', [0x33] = '<', [0x34] = '>',
    [0x35] = '?', [0x39] = ' ',
};

static volatile char queue[KEY_QUEUE_SIZE];
static volatile uint32_t queue_head;
static volatile uint32_t queue_tail;

static bool shift_left;
static bool shift_right;
static bool caps_lock;
static bool extended;

static void keyboard_push(char c) {
  uint32_t next = (queue_head + 1) % KEY_QUEUE_SIZE;
  if (next == queue_tail) {
    return; /* Queue full: drop the key rather than overwrite unread input. */
  }

  queue[queue_head] = c;
  queue_head = next;
}

void keyboard_init(void) {
  queue_head = 0;
  queue_tail = 0;
  shift_left = false;
  shift_right = false;
  caps_lock = false;
  extended = false;
}

void keyboard_handle_scancode(uint8_t scancode) {
  if (scancode == 0xE0) {
    extended = true;
    return;
  }

  if (extended) {
    /* Ignore extended keys (arrows, keypad enter, right ctrl, and so on). */
    extended = false;
    return;
  }

  bool released = (scancode & 0x80) != 0;
  uint8_t code = scancode & 0x7F;

  if (code == 0x2A) {
    shift_left = !released;
    return;
  }

  if (code == 0x36) {
    shift_right = !released;
    return;
  }

  if (code == 0x3A) {
    if (!released) {
      caps_lock = !caps_lock;
    }
    return;
  }

  if (released) {
    return;
  }

  char c = keymap[code];
  if (c == 0) {
    return;
  }

  bool shift = shift_left || shift_right;

  if (c >= 'a' && c <= 'z') {
    if (shift != caps_lock) {
      c = (char)(c - 'a' + 'A');
    }
  } else if (shift) {
    c = shift_keymap[code];
  }

  if (c != 0) {
    keyboard_push(c);
  }
}

bool keyboard_getchar(char *out) {
  if (queue_tail == queue_head) {
    return false;
  }

  *out = queue[queue_tail];
  queue_tail = (queue_tail + 1) % KEY_QUEUE_SIZE;
  return true;
}
