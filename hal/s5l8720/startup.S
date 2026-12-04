.syntax unified
.cpu arm1176jzf-s
.arm
.section .vectors,"ax",%progbits
.balign 32
.global ln_start
ln_start:
    .rept 8
    ldr pc, [pc, #24]
    .endr
    .word ln_platform_reset, ln_undefined, ln_software_interrupt, ln_prefetch_abort
    .word ln_data_abort, ln_reserved, ln_s5l8720_irq_entry, ln_s5l8720_fiq_entry
.section .text.startup,"ax",%progbits
.global ln_reset_continue
ln_reset_continue:
    msr cpsr_c, #0xd7
    ldr sp, =__abort_stack
    msr cpsr_c, #0xdb
    ldr sp, =__undef_stack
    msr cpsr_c, #0xd2
    ldr sp, =__irq_stack
    msr cpsr_c, #0xd1
    ldr sp, =__fiq_stack
    msr cpsr_c, #0xd3
    ldr sp, =__stack_top
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    bl ln_n58_native_boot_admit
#endif
    ldr r0, =__bss_start
    ldr r1, =__bss_end
    mov r2, #0
1:  cmp r0, r1
    strlo r2, [r0], #4
    blo 1b
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
    ldr r0, =__player_bss
    ldr r1, =__player_bss_end
3:  cmp r0, r1
    strlo r2, [r0], #4
    blo 3b
    /* Private native controller state has the same CPU memory attributes,
     * but is excluded from all ordinary player lifecycle reset ranges. */
    ldr r0, =__native_owner_start
    ldr r1, =__native_owner_end
4:  cmp r0, r1
    strlo r2, [r0], #4
    blo 4b
#endif
    bl ln_main
2:  b 2b
.macro fault name,reason,adjust
\name:
    sub r1, lr, #\adjust
    mrs r2, spsr
    mov r0, #\reason
    bl ln_panic
    b 2b
.endm
fault ln_undefined,1,4
fault ln_software_interrupt,2,4
fault ln_prefetch_abort,3,4
fault ln_data_abort,4,8
fault ln_reserved,5,4
