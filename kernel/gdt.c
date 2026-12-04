#include "gdt.h"

#define GDT_ENTRIES 7

#define GDT_KERNEL_CODE 1
#define GDT_KERNEL_DATA 2
#define GDT_USER_DATA   3  /* index 3 -> selector 0x18, user data */
#define GDT_USER_CODE   4  /* index 4 -> selector 0x20, user code */
#define GDT_TSS_LOW     5  /* index 5 -> selector 0x28, TSS descriptor low */
#define GDT_TSS_HIGH    6  /* index 6 -> TSS descriptor high (base bits 32-63) */

#define GDT_ACCESS_PRESENT   0x80
#define GDT_ACCESS_DPL0      0x00
#define GDT_ACCESS_DPL3      0x60
#define GDT_ACCESS_CODE      0x18
#define GDT_ACCESS_DATA      0x10
#define GDT_ACCESS_EXEC      0x08
#define GDT_ACCESS_RW        0x02
#define GDT_ACCESS_ACCESSED  0x01
/* Type 0001 = available 64-bit TSS, system (S=0), DPL=0, present. */
#define GDT_ACCESS_TSS       0x89

#define GDT_GRAN_4K          0x80
#define GDT_GRAN_LONG        0x20

static struct gdt_entry gdt[GDT_ENTRIES];
static struct gdt_ptr gdt_pointer;

/* The TSS lives in kernel .bss (identity-mapped via HHDM at kernel init).
 * It must remain resident for the lifetime of the kernel. */
static struct tss tss;

/* Kernel stack for IST1 (double fault).  16 KiB, 16-byte aligned,
 * growing downward.  The rsp0 stack (kstack_syscall_top) is defined in
 * syscall.S and shared with syscall_entry. */
static uint8_t kstack_ist1[16384] __attribute__((aligned(16)));


uint64_t gdt_get_rsp0_top(void) {
  extern char kstack_syscall_top[];
  return (uint64_t)kstack_syscall_top;
}

uint64_t gdt_get_ist1_top(void) {
  return (uint64_t)(kstack_ist1 + sizeof(kstack_ist1));
}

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

/* Set a 64-bit base for a descriptor that spans two GDT slots (e.g. TSS).
 * The low slot holds base bits 0-31, the high slot holds base bits 32-63. */
static void gdt_set_gate_64base(uint32_t index_low, uint32_t index_high,
                                uint64_t base, uint32_t limit,
                                uint8_t access, uint8_t granularity) {
    gdt_set_gate(index_low, (uint32_t)(base & 0xFFFFFFFF), limit,
                 access, granularity);

    /* In a 64-bit TSS descriptor the high 8 bytes are laid out as:
     *   bytes 0-1: base bits 32-47 (stored in our limit_low field)
     *   bytes 2-3: base bits 48-63 (stored in our base_low field)
     *   bytes 4-7: reserved, must be zero */
    gdt[index_high].limit_low = (uint16_t)((base >> 32) & 0xFFFF);
    gdt[index_high].base_low = (uint16_t)((base >> 48) & 0xFFFF);
    gdt[index_high].base_middle = 0;
    gdt[index_high].access = 0;
    gdt[index_high].granularity = 0;
    gdt[index_high].base_high = 0;
}

struct tss *gdt_get_tss(void) { return &tss; }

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

    /* User data: ring 3, writable.  Placed at index 3 (selector 0x18) so
     * that sysretq can load SS = 0x18 | 3 = 0x1B. */
    gdt_set_gate(GDT_USER_DATA, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL3 |
                     GDT_ACCESS_DATA | GDT_ACCESS_RW,
                 GDT_GRAN_4K);

    /* User code: ring 3, executable, readable, 64-bit.  Placed at index 4
     * (selector 0x20) so that sysretq can load CS = 0x20 | 3 = 0x23. */
    gdt_set_gate(GDT_USER_CODE, 0, 0xFFFFF,
                 GDT_ACCESS_PRESENT | GDT_ACCESS_DPL3 |
                     GDT_ACCESS_CODE | GDT_ACCESS_EXEC | GDT_ACCESS_RW,
                 GDT_GRAN_4K | GDT_GRAN_LONG);

    /* TSS descriptor: 16 bytes spanning two GDT slots (index 5 and 6).
     * Access byte 0x89 = present, DPL 0, system, available 64-bit TSS.
     * Limit = sizeof(tss) - 1, granularity byte = 0 (byte-granular limit). */
    gdt_set_gate_64base(GDT_TSS_LOW, GDT_TSS_HIGH,
                        (uint64_t)&tss, (uint32_t)(sizeof(tss) - 1),
                        GDT_ACCESS_TSS, 0);

    gdt_load(&gdt_pointer);

    /* Load the task register.  After this, hardware switches to rsp0 on
     * ring-0 transitions from ring 3, and IST1 handles double faults. */
    tss_load(TSS_SEL);
}
