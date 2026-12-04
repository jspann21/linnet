.syntax unified
.cpu arm1176jzf-s
.arm
.text
.global ln_platform_reset
/* Native entry accepts the qualified physical, cache/MMU-disabled envelope.
 * Clock/MIU ownership stays with the preceding N58 admission routine.
 * ARM1176 CP15/VBAR facts: ARM DDI 0301H, System Control Coprocessor. */
ln_platform_reset:
    msr cpsr_c, #0xd3
    mrc p15, 0, r0, c0, c0, 0
    ldr r1, =0xff0ffff0
    and r0, r0, r1
    ldr r1, =0x410fb760
    cmp r0, r1
    bne ln_s5l8720_entry_refused
    mrc p15, 0, r0, c1, c0, 0
    ldr r1, =0x10001085
    tst r0, r1
    bne ln_s5l8720_entry_refused
    /* Use the current security world's aligned native vector base. High
     * vectors and vectored interrupts must not override the native table. */
    bic r0, r0, #0x2000
    bic r0, r0, #0x01000000
    mcr p15, 0, r0, c1, c0, 0
    ldr r0, =ln_start
    mcr p15, 0, r0, c12, c0, 0
    mov r0, #0
    mcr p15, 0, r0, c7, c10, 4
    mcr p15, 0, r0, c7, c5, 0
    mcr p15, 0, r0, c7, c5, 6
    mcr p15, 0, r0, c7, c5, 4
    b ln_reset_continue
ln_s5l8720_entry_refused:
    /* No stack, peripheral writes or speculative cache cleanup on refusal. */
    b ln_s5l8720_entry_refused
