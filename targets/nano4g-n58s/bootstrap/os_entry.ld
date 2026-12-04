ENTRY(ln_n58_os_entry)
MEMORY { SRAM (rwx) : ORIGIN = 0x22026000, LENGTH = 0x5000 }
SECTIONS {
 .text : { *(.text.start) *(.text*) *(.rodata*) } > SRAM
 .data : { *(.data*) } > SRAM
 .bss (NOLOAD) : { *(.bss*) *(COMMON) } > SRAM
 /DISCARD/ : { *(.comment) *(.note*) *(.ARM.exidx*) *(.ARM.extab*) }
 ASSERT(SIZEOF(.bss)==0,"Native image admission must not depend on initialized BSS")
}
