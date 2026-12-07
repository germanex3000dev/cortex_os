#include "initrd.h"
#include "serial.h"

#include <stddef.h>

/* ---- ustar header ------------------------------------------------------- */

#define TAR_BLOCK 512u

struct tar_header {
  char name[100];
  char mode[8];
  char uid[8];
  char gid[8];
  char size[12];
  char mtime[12];
  char chksum[8];
  char typeflag;
  char linkname[100];
  char magic[6];
  char version[2];
  char uname[32];
  char gname[32];
  char devmajor[8];
  char devminor[8];
  char prefix[155];
  char pad[12];
};

/* ---- table -------------------------------------------------------------- */

static struct initrd_file files[INITRD_MAX_FILES];
static uint64_t file_count;
/* Writable capacity of each file: its data padded to a full tar block. */
static uint64_t capacity[INITRD_MAX_FILES];

static bool header_is_zero(const struct tar_header *h) {
  const uint8_t *p = (const uint8_t *)h;
  for (uint32_t i = 0; i < TAR_BLOCK; i++) {
    if (p[i] != 0) {
      return false;
    }
  }
  return true;
}

/* Octal field -> uint64.  Returns false on garbage. */
static bool parse_octal(const char *field, uint32_t len, uint64_t *out) {
  uint64_t value = 0;
  bool seen_digit = false;

  for (uint32_t i = 0; i < len; i++) {
    char c = field[i];
    if (c == ' ' || c == '\0') {
      continue; /* padding */
    }
    if (c < '0' || c > '7') {
      /* GNU base-256 encoding (high bit set) or corrupt data. */
      return seen_digit;
    }
    seen_digit = true;
    value = (value << 3) | (uint64_t)(c - '0');
  }

  *out = value;
  return true;
}

static uint32_t tar_checksum(const struct tar_header *h) {
  uint32_t sum = 0;
  const uint8_t *p = (const uint8_t *)h;

  for (uint32_t i = 0; i < TAR_BLOCK; i++) {
    /* The chksum field itself is treated as spaces. */
    if (i >= 148 && i < 156) {
      sum += ' ';
    } else {
      sum += p[i];
    }
  }
  return sum;
}

/* Copy `src` into `dst` while stripping a leading '/' and any leading "./".
 * Also collapses a redundant "dir/../" style prefix is NOT attempted: tar
 * archives we build only contain simple relative paths. */
static void normalise_path(char *dst, uint32_t dst_len, const char *src) {
  uint32_t o = 0;

  while (*src == '/') {
    src++;
  }
  while (src[0] == '.' && src[1] == '/') {
    src += 2;
  }

  while (*src != '\0' && o + 1 < dst_len) {
    dst[o++] = *src++;
  }
  dst[o] = '\0';
}

/* ---- public API --------------------------------------------------------- */

uint64_t initrd_init(const void *data, uint64_t size) {
  file_count = 0;

  if (data == NULL || size < TAR_BLOCK) {
    serial_write("INITRD: no archive\n");
    return 0;
  }

  const uint8_t *base = (const uint8_t *)data;
  uint64_t offset = 0;

  while (offset + TAR_BLOCK <= size) {
    const struct tar_header *h = (const struct tar_header *)(base + offset);

    if (header_is_zero(h)) {
      break; /* end of archive (tar pads with zero blocks) */
    }

    uint64_t claimed = 0;
    if (!parse_octal(h->size, sizeof(h->size), &claimed)) {
      serial_write("INITRD: bad size field, stopping\n");
      break;
    }

    /* Verify the header checksum so we stop on corrupted data instead of
     * indexing garbage. */
    uint64_t stored = 0;
    if (!parse_octal(h->chksum, sizeof(h->chksum), &stored) ||
        stored != tar_checksum(h)) {
      serial_write("INITRD: header checksum mismatch, stopping\n");
      break;
    }

    uint64_t data_off = offset + TAR_BLOCK;
    if (claimed > size || data_off + claimed > size) {
      serial_write("INITRD: entry overruns archive, stopping\n");
      break;
    }

    char type = h->typeflag;
    if (type == '0' || type == '\0') { /* regular file */
      if (file_count >= INITRD_MAX_FILES) {
        serial_write("INITRD: file table full\n");
        break;
      }

      /* Compose the full path: ustar splits long names into prefix + name. */
      char full[INITRD_MAX_PATH * 2];
      uint32_t o = 0;
      bool have_prefix = h->magic[0] != '\0';
      if (have_prefix && h->prefix[0] != '\0') {
        for (uint32_t i = 0; i < sizeof(h->prefix) && h->prefix[i] != '\0' &&
                              o + 1 < sizeof(full);
             i++) {
          full[o++] = h->prefix[i];
        }
        full[o++] = '/';
      }
      for (uint32_t i = 0; i < sizeof(h->name) && h->name[i] != '\0' &&
                            o + 1 < sizeof(full);
           i++) {
        full[o++] = h->name[i];
      }
      full[o] = '\0';

      struct initrd_file *f = &files[file_count];
      normalise_path(f->path, sizeof(f->path), full);
      f->size = claimed;
      f->data = base + data_off;
      capacity[file_count] =
          ((claimed + TAR_BLOCK - 1) / TAR_BLOCK) * TAR_BLOCK;

      if (f->path[0] != '\0') {
        file_count++;
      }
    }

    /* Advance past the header + data, padded to 512-byte blocks. */
    offset = data_off + ((claimed + TAR_BLOCK - 1) / TAR_BLOCK) * TAR_BLOCK;
  }

  serial_write("INITRD: files: ");
  serial_write_hex(file_count);
  serial_write("\n");

  return file_count;
}

static int find_index(const char *path) {
  if (path == NULL) {
    return -1;
  }

  while (*path == '/' || (path[0] == '.' && path[1] == '/')) {
    if (*path == '/') {
      path++;
    } else {
      path += 2;
    }
  }

  if (*path == '\0') {
    return -1;
  }

  for (uint64_t i = 0; i < file_count; i++) {
    const char *a = files[i].path;
    const char *b = path;
    while (*a != '\0' && *b != '\0' && *a == *b) {
      a++;
      b++;
    }
    if (*a == '\0' && *b == '\0') {
      return (int)i;
    }
  }

  return -1;
}

const struct initrd_file *initrd_find(const char *path) {
  int i = find_index(path);
  return i < 0 ? NULL : &files[i];
}

int initrd_write(const char *path, const void *buf, uint64_t len) {
  int i = find_index(path);
  if (i < 0 || len > capacity[i]) {
    return -1;
  }

  uint8_t *dst = (uint8_t *)files[i].data;
  const uint8_t *src = (const uint8_t *)buf;
  for (uint64_t j = 0; j < len; j++) {
    dst[j] = src[j];
  }
  files[i].size = len;
  return 0;
}

uint64_t initrd_count(void) { return file_count; }

const struct initrd_file *initrd_at(uint64_t index) {
  if (index >= file_count) {
    return NULL;
  }
  return &files[index];
}
