.syntax unified
.cpu arm1176jzf-s
.arm
.section .rodata.handoff,"a",%progbits
.global ln_n58_handoff_start, ln_n58_handoff_end
ln_n58_handoff_start:
    msr cpsr_c, #0xd3
1:  ldrb r4, [r0], #1
    strb r4, [r1], #1
    subs r2, r2, #1
    bne 1b
    mov r4, #0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mcr p15, 0, r4, c7, c5, 4
    /* A copied monitor is a cold entry. r0 previously held the end of the
     * source buffer, which guarded sources correctly refuse as a return tag. */
    mov r0, #0
    bx r3
ln_n58_handoff_end:
