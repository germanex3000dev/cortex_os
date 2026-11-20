#ifndef GDT_H
#define GDT_H

#include <stdint.h>

struct gdt_entry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t base_middle;
    uint8_t access;
    uint8_t granularity;
    uint8_t base_high;
} __attribute__((packed));

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} __attribute__((packed));

/* 64-bit Task State Segment (104 bytes, packed).
 * Layout per Intel SDM Vol 3, Figure 7-7. iopb_offset = sizeof(tss) means
 * there is no I/O permission bitmap. */
struct tss {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint32_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint32_t reserved2;
    uint32_t reserved3;
    uint16_t iopb_offset;
    uint8_t reserved4[6]; /* pad to 104 bytes */
} __attribute__((packed));

/* Segment selector constants (index << 3 | RPL).
 * Note: GDT index 3 holds a user DATA descriptor and index 4 a user CODE
 * descriptor (data-then-code order, required for sysret).  The RPL bits
 * select ring 3. */
#define KERNEL_CS 0x08  /* index 1, RPL 0 */
#define KERNEL_DS 0x10  /* index 2, RPL 0 */
#define USER_DS   0x1B  /* index 3, RPL 3 */
#define USER_CS   0x23  /* index 4, RPL 3 */
#define TSS_SEL   0x28  /* index 5, RPL 0 */

void gdt_init(void);

/* Assembly helper: load GDTR and reload all segment registers. */
void gdt_load(const struct gdt_ptr *ptr);

/* Assembly helper: load the task register with a TSS selector. */
void tss_load(uint16_t sel);

/* Return a pointer to the TSS so the kernel can set rsp0 / ist pointers. */
struct tss *gdt_get_tss(void);

/* Return the top of the kernel stacks used by TSS rsp0 and IST1. */
uint64_t gdt_get_rsp0_top(void);
uint64_t gdt_get_ist1_top(void);

#endif
