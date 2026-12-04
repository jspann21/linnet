.syntax unified
.cpu arm1176jzf-s
.arm
.section .text.start,"ax",%progbits
.global ln_n58_start
ln_n58_start:
    msr cpsr_c, #0xd3
#if defined(LINNET_N58_PUBLISH_DEVELOPMENT_RETURN) || defined(LINNET_N58_GUARDED_RECOVERY_RUNTIME)
    mov r4, r0
#ifdef LINNET_N58_GUARDED_RECOVERY_RUNTIME
    mov r5, r1
    mov r6, r2
#endif
#endif
    mov r0, #0
    mcr p15, 0, r0, c7, c14, 0
    mcr p15, 0, r0, c7, c10, 4
    mcr p15, 0, r0, c7, c5, 0
    mrc p15, 0, r1, c1, c0, 0
    bic r1, r1, #0x1000
    bic r1, r1, #5
    mcr p15, 0, r1, c1, c0, 0
    mcr p15, 0, r0, c7, c5, 4
    ldr sp, =0x2202bff0
    ldr r1, =__bss_start
    ldr r2, =__bss_end
1:  cmp r1, r2
    strlo r0, [r1], #4
    blo 1b
#ifdef LINNET_N58_GUARDED_RECOVERY_RUNTIME
    mov r0, r4
    mov r1, r5
    mov r2, r6
    bl ln_n58_guarded_recovery_main
#else
#ifdef LINNET_N58_PUBLISH_DEVELOPMENT_RETURN
    ldr r1, =ln_n58_guarded_return_tag
    str r4, [r1]
#endif
    bl ln_n58_monitor
#endif
2:  b 2b
