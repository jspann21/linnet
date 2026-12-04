/* RAM-only native bring-up runtime. Its first 64 KiB stays reserved while
 * executing; the SRAM monitor staging window and SRAM stack remain separate. */
ENTRY(ln_n58_start)
SECTIONS {
  . = 0x08000000;
  .text : { KEEP(*(.text.start)) *(.text*) *(.rodata*) }
  .data : { *(.data*) }
  . = ALIGN(32);
  __bss_start = .;
  .bss (NOLOAD) : { *(.bss*) *(COMMON) }
  . = ALIGN(32);
  __bss_end = .;
  . = 0x08010000;
  .dram.ecc (NOLOAD) : { *(.dram.ecc) }
  __ecc_end = .;
  . = 0x08020000;
  .dram.volume (NOLOAD) : { *(.dram.volume) }
  __volume_end = .;
  . = 0x08040000;
  .dram.filesystem (NOLOAD) : { *(.dram.filesystem) }
  __filesystem_end = .;
  . = 0x08600000;
  .dram.display (NOLOAD) : { *(.dram.display) }
  __display_end = .;
  /DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) *(.comment) }
}
ASSERT(__bss_end <= 0x08010000, "Nano SDRAM runtime exceeds its resident reservation")
ASSERT(__ecc_end <= 0x08020000, "Nano BCH workspace exceeds its protected reservation")
ASSERT(__volume_end <= 0x08040000, "Nano volume workspace exceeds its protected reservation")
ASSERT(__filesystem_end <= 0x08050000, "Nano filesystem workspace exceeds its protected reservation")
ASSERT(__display_end <= 0x08650000, "Nano display buffers exceed their protected reservation")
