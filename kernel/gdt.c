#include "gdt.h"

#define GDT_ENTRIES 5

#define GDT_KERNEL_CODE 1
#define GDT_KERNEL_DATA 2
#define GDT_USER_CODE   3
#define GDT_USER_DATA   4

#define GDT_ACCESS_PRESENT   0x80
#define GDT_ACCESS_DPL0      0x00
#define GDT_ACCESS_DPL3      0x60
#define GDT_ACCESS_CODE      0x18
#define GDT_ACCESS_DATA      0x10
#define GDT_ACCESS_EXEC      0x08
#define GDT_ACCESS_RW        0x02
#define GDT_ACCESS_ACCESSED  0x01

#define GDT_GRAN_4K          0x80
#define GDT_GRAN_LONG        0x20

static struct gdt_entry gdt[GDT_ENTRIES];
static struct gdt_ptr gdt_pointer;

static void gdt_set_gate(uint32_t index, uint32_t base, uint32_t limit,
                         uint8_t access, uint8_t granularity) {
    gdt[index].base_low = (uint16_t)(base & 0xFFFF);
    gdt[index].base_middle = (uint8_t)((base >> 16) & 0xFF);
    gdt[index].base_high = (uint8_t)((base >> 24) & 0xFF);

    gdt[index].limit_low = (uint16_t)(limit & 0xFFFF);
    gdt[index].granularity = (uint8_t)((limit >> 16) & 0x0F);
    gdt[index].granularity |= granularity & 0xF0;

    gdt[index].access = access;
}

void gdt_init(void) {
    gdt_pointer.limit = (uint16_t)(sizeof(gdt) - 1);
    gdt_pointer.base = (uint64_t)&gdt;

    /* Null descriptor. */
    gdt_set_gate(0, 0, 0, 0, 0);

    /* Kernel code: ring 0, executable, readable, 64-bit. */
    gdt_set_gate(GDT_KERNEL_CODE, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL0 |
                     GDT_ACCESS_CODE | GDT_ACCESS_EXEC | GDT_ACCESS_RW,
                 GDT_GRAN_4K | GDT_GRAN_LONG);

    /* Kernel data: ring 0, writable. */
    gdt_set_gate(GDT_KERNEL_DATA, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL0 |
                     GDT_ACCESS_DATA | GDT_ACCESS_RW,
                 GDT_GRAN_4K);

    /* User code: ring 3, executable, readable, 64-bit. */
    gdt_set_gate(GDT_USER_CODE, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL3 |
                     GDT_ACCESS_CODE | GDT_ACCESS_EXEC | GDT_ACCESS_RW,
                 GDT_GRAN_4K | GDT_GRAN_LONG);

    /* User data: ring 3, writable. */
    gdt_set_gate(GDT_USER_DATA, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL3 |
                     GDT_ACCESS_DATA | GDT_ACCESS_RW,
                 GDT_GRAN_4K);

    gdt_load(&gdt_pointer);
}
