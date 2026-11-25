OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)

/* User programs are linked at 0x400000 - the ELF loader maps PT_LOAD
 * segments at their linked virtual addresses inside user space. */
SECTIONS {
  . = 0x400000;

  .text : { *(.text .text.*) }
  . = ALIGN(0x1000);

  .rodata : { *(.rodata .rodata.*) }
  . = ALIGN(0x1000);

  .data : { *(.data .data.*) }
  .bss  : { *(.bss .bss.*) *(COMMON) }

  /DISCARD/ : { *(.eh_frame*) *(.note*) *(.comment*) }
}
