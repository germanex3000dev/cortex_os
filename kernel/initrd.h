#ifndef INITRD_H
#define INITRD_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Initramfs support: parses a ustar archive (the Limine module passed via
 * module_path in limine.conf, or the module provided by the EFI loader).
 *
 * Files are stored zero-copy: entries point directly into the archive image,
 * which lives in EXECUTABLE_AND_MODULES/BOOTLOADER_RECLAIMABLE memory and is
 * therefore reachable through the HHDM for the whole lifetime of the kernel.
 */

#define INITRD_MAX_FILES 128
#define INITRD_MAX_PATH  128

struct initrd_file {
  char path[INITRD_MAX_PATH]; /* normalised: no leading '/', no "./" */
  uint64_t size;              /* file size in bytes */
  const uint8_t *data;        /* pointer into the archive image */
};

/* Parse an initrd archive.  data == NULL (or size == 0) means "no initrd";
 * the initrd is then simply empty.  Returns the number of files found. */
uint64_t initrd_init(const void *data, uint64_t size);

/* Look up a file by path (leading '/' and "./" are ignored). */
const struct initrd_file *initrd_find(const char *path);

/* Overwrite an initrd file in place (up to its 512-byte archive block).
 * Returns 0 on success, -1 if the path is unknown or len is too large. */
int initrd_write(const char *path, const void *buf, uint64_t len);

/* Directory-style access for the shell `ls` command. */
uint64_t initrd_count(void);
const struct initrd_file *initrd_at(uint64_t index);

#endif
