ENTRY(ln_n58_start)
SECTIONS {
  . = 0x22000050;
  .text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  __image_end = .;
  . = ALIGN(32);
  __bss_start = .;
  .bss (NOLOAD) : { *(.bss*) *(COMMON) }
  . = ALIGN(32);
  __bss_end = .;
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
ASSERT(__bss_end <= 0x22010000, "Nano SRAM monitor exceeds its reserved window")
