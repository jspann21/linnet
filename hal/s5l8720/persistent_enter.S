.syntax unified
.cpu arm1176jzf-s
.arm
#include "hal/s5l8720/memory_layout.h"
.section .rodata.persistent_enter,"a",%progbits
.balign 4
.global ln_persistent_enter_begin,ln_persistent_enter_end
/* Copy to admitted SRAM before calling: r0=source, r1=bytes, r2=load,
 * r3=entry. Caller must validate disjoint ranges, disable caches/MMU, and
 * quiesce every DMA owner first. This primitive does not perform admission. */
ln_persistent_enter_begin:
    msr cpsr_c, #0xd3
    ldr sp, 3f
1:  cmp r1, #4
    ldrhs r4, [r0], #4
    strhs r4, [r2], #4
    subhs r1, r1, #4
    bhs 1b
2:  cmp r1, #0
    ldrbne r4, [r0], #1
    strbne r4, [r2], #1
    subne r1, r1, #1
    bne 2b
    mov r4, #0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mcr p15, 0, r4, c7, c5, 6
    mcr p15, 0, r4, c7, c5, 4
    bx r3
.balign 4
3:  .word LN_N58_HANDOFF_STACK
ln_persistent_enter_end:
