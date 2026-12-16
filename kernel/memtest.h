#ifndef MEMTEST_H
#define MEMTEST_H

/* Run the in-kernel memory subsystem self-test (slab, page-table reclamation,
 * accessed/dirty bits, huge-page splitting and copy-on-write). */
void memtest_run(void);

#endif
