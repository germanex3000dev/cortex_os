#include "gdt.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "process.h"
#include "serial.h"
#include "syscall.h"
#include <stdint.h>

#define PIC1_COMMAND 0x20
#define PIC1_DATA 0x21
#define PIC2_COMMAND 0xA0
#define PIC2_DATA 0xA1

#define ICW1_INIT 0x10
#define ICW1_ICW4 0x01
#define ICW4_8086 0x01

#define IDT_FLAG_PRESENT 0x80
#define IDT_FLAG_DPL0 0x00
#define IDT_FLAG_INTERRUPT 0x0E

static struct idt_entry idt[IDT_ENTRIES];
static struct idt_ptr idt_pointer;
static volatile uint64_t ticks = 0;

extern void (*isr_stub_table[])(void);
extern char kstack_syscall_top[];

/* Assembly helper: load IDTR. */
extern void idt_load(const struct idt_ptr *ptr);

static const char *exception_names[32] = {
    "Divide error",
    "Debug",
    "Non-maskable interrupt",
    "Breakpoint",
    "Overflow",
    "Bound range exceeded",
    "Invalid opcode",
    "Device not available",
    "Double fault",
    "Coprocessor segment overrun",
    "Invalid TSS",
    "Segment not present",
    "Stack-segment fault",
    "General protection fault",
    "Page fault",
    "Reserved",
    "x87 floating-point exception",
    "Alignment check",
    "Machine check",
    "SIMD floating-point exception",
    "Virtualization exception",
    "Control protection exception",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Hypervisor injection exception",
    "VMM communication exception",
    "Security exception",
    "Reserved",
};

static void idt_set_gate(uint8_t vector, uint64_t handler) {
  idt[vector].offset_low = (uint16_t)(handler & 0xFFFF);
  idt[vector].selector = 0x08;
  idt[vector].ist = 0;
  idt[vector].flags = IDT_FLAG_PRESENT | IDT_FLAG_DPL0 | IDT_FLAG_INTERRUPT;
  idt[vector].offset_middle = (uint16_t)((handler >> 16) & 0xFFFF);
  idt[vector].offset_high = (uint32_t)((handler >> 32) & 0xFFFFFFFF);
  idt[vector].zero = 0;
}

static void pic_remap(void) {
  uint8_t master_mask = inb(PIC1_DATA);
  uint8_t slave_mask = inb(PIC2_DATA);

  outb(PIC1_COMMAND, ICW1_INIT | ICW1_ICW4);
  io_wait();
  outb(PIC2_COMMAND, ICW1_INIT | ICW1_ICW4);
  io_wait();

  outb(PIC1_DATA, 0x20); /* master vectors start at 32 */
  io_wait();
  outb(PIC2_DATA, 0x28); /* slave vectors start at 40 */
  io_wait();

  outb(PIC1_DATA, 0x04); /* slave on IRQ2 */
  io_wait();
  outb(PIC2_DATA, 0x02); /* cascade identity */
  io_wait();

  outb(PIC1_DATA, ICW4_8086);
  io_wait();
  outb(PIC2_DATA, ICW4_8086);
  io_wait();

  (void)master_mask;
  (void)slave_mask;

  /* Unmask only the timer (IRQ0) and keyboard (IRQ1). */
  outb(PIC1_DATA, 0xFC);
  outb(PIC2_DATA, 0xFF);
}

static uint64_t rdmsr(uint32_t msr) {
  uint32_t low;
  uint32_t high;
  __asm__ volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(msr));
  return ((uint64_t)high << 32) | low;
}

static void wrmsr(uint32_t msr, uint64_t value) {
  __asm__ volatile("wrmsr"
                   :
                   : "c"(msr), "a"((uint32_t)value),
                     "d"((uint32_t)(value >> 32)));
}

/* Limine enables the local APIC, which leaves legacy PIC interrupts (ExtINT
 * via LVT0) masked. We do not use the APIC yet, so disable it and let the
 * 8259 PIC drive the CPU's INTR line directly. */
static void lapic_disable(void) {
  uint64_t apic_base = rdmsr(0x1B); /* IA32_APIC_BASE */
  wrmsr(0x1B, apic_base & ~(1ULL << 11));
}

void idt_init(void) {
  idt_pointer.limit = (uint16_t)(sizeof(idt) - 1);
  idt_pointer.base = (uint64_t)&idt;

  for (uint32_t i = 0; i < IDT_ENTRIES; i++) {
    idt[i].offset_low = 0;
    idt[i].selector = 0;
    idt[i].ist = 0;
    idt[i].flags = 0;
    idt[i].offset_middle = 0;
    idt[i].offset_high = 0;
    idt[i].zero = 0;
  }

  for (uint32_t i = 0; i < 32 + IRQ_COUNT; i++) {
    idt_set_gate((uint8_t)i, (uint64_t)isr_stub_table[i]);
  }

  /* Double fault (vector 8) uses IST1 so that a corrupt kernel stack
   * cannot cause a triple fault.  NMI (2) and machine check (18) also
   * use dedicated IST slots. */
  idt_set_ist(8, 1);  /* double fault -> IST1 */
  idt_set_ist(2, 2);  /* NMI -> IST2 */
  idt_set_ist(18, 3); /* machine check -> IST3 */

  pic_remap();
  idt_load(&idt_pointer);
  lapic_disable();

  __asm__ volatile("sti");
}

void idt_set_ist(uint8_t vector, uint8_t ist) {
  idt[vector].ist = ist;
}

uint64_t timer_ticks(void) { return ticks; }

static inline uint64_t read_cr2(void) {
  uint64_t v;
  __asm__ volatile("mov %%cr2, %0" : "=r"(v));
  return v;
}

static void exception_halt(struct interrupt_frame *frame) {
  __asm__ volatile("cli");   /* stop interrupts first */
  uint64_t cr2 = read_cr2(); /* grab CR2 before anything else */

  /* User page faults may be resolved by demand paging, stack growth or
   * copy-on-write.  Return without touching the interrupt frame so IRETQ
   * retries the faulting instruction. */
  if (frame->vector == 14 && (frame->cs & 3) != 0) {
    if (process_handle_page_fault(cr2, frame->error)) {
      return;
    }
  }

  const char *name = "unknown exception";
  if (frame->vector < 32) {
    name = exception_names[frame->vector];
  }

  serial_write("\n*** CPU EXCEPTION: ");
  serial_write(name);
  serial_write(" (vector ");
  serial_write_hex(frame->vector);
  serial_write(") ***\nRIP: ");
  serial_write_hex(frame->rip);
  serial_write("\nError code: ");
  serial_write_hex(frame->error);
  serial_write("\nRSP: ");
  serial_write_hex(frame->rsp);
  serial_write("\nCS: ");
  serial_write_hex(frame->cs);
  serial_write("\nRFLAGS: ");
  serial_write_hex(frame->rflags);

  if (frame->vector == 14) {
    serial_write("\nCR2 (fault address): ");
    serial_write_hex(cr2);
    serial_write("\nCause: ");

    uint64_t e = frame->error;

    if (e & 1) {
      serial_write("protection-violation");
    } else {
      serial_write("not-present ");
    }

    if (e & 2) {
      serial_write("write ");
    } else {
      serial_write("read ");
    }

    if (e & 4) {
      serial_write("user-mode ");
    } else {
      serial_write("kernel-mode ");
    }

    if (e & 8) {
      serial_write("reserved-bit ");
    }

    if (e & 16) {
      serial_write("instruction-fetch ");
    }
  }

  serial_write("\n");

  /* A fault from ring 3 (CS & 3 != 0) kills the user process but must not
   * bring down the kernel.  Rewrite the saved interrupt frame so that
   * IRETQ returns to kernel mode at user_fault_return, which restores the
   * kernel RSP and returns from run_user_program() to the shell. */
  if ((frame->cs & 3) != 0) {
    serial_write("USER PROCESS KILLED\n");

    frame->rip = (uint64_t)&user_fault_return;
    frame->cs = KERNEL_CS;
    frame->rflags = 0x202; /* IF set */
    frame->rsp = (uint64_t)&kstack_syscall_top;
    frame->ss = KERNEL_DS;
    return; /* isr_common will IRETQ to user_fault_return */
  }

  serial_write("Kernel halted. \n");

  for (;;) {
    __asm__ volatile("hlt");
  }
}

void isr_dispatch(struct interrupt_frame *frame) {
  uint64_t vector = frame->vector;

  if (vector < 32) {
    exception_halt(frame);
  }

  if (vector >= 32 && vector < 32 + IRQ_COUNT) {
    if (vector == 32) {
      ticks++;
    } else if (vector == 33) {
      keyboard_handle_scancode(inb(0x60));
    }

    if (vector >= 40) {
      outb(PIC2_COMMAND, 0x20);
    }
    outb(PIC1_COMMAND, 0x20);
  }
}
