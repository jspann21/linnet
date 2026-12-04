ENTRY(ln_n58_start)
SECTIONS {
  . = 0x22026000;
  .text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  . = ALIGN(32);
  __bss_start = .;
  .bss (NOLOAD) : { *(.bss*) *(COMMON) }
  . = ALIGN(32);
  __bss_end = .;
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
ASSERT(__bss_end <= 0x2202b000, "Apple handoff overlaps its SRAM stack")
