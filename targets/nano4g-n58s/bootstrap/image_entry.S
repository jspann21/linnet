/* Position-independent SRAM entry for the two BootROM image layouts.
 * Hardware format reference: boot-route.toml. This is Linnet's own startup.
 * The payload is always the read-only monitor, never a NAND writer. */
.syntax unified
.cpu arm1176jzf-s
.arm
.section .text,"ax",%progbits
.global ln_n58_image_entry
ln_n58_image_entry:
    msr cpsr_c, #0xd3
    mov r4, #0
    ldr r5, =0x3c800000
    str r4, [r5]
    mcr p15, 0, r4, c7, c14, 0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mrc p15, 0, r5, c1, c0, 0
    bic r5, r5, #0x1000
    bic r5, r5, #5
    mcr p15, 0, r5, c1, c0, 0
    mcr p15, 0, r4, c7, c5, 4
    adr r0, payload
    ldr r1, =0x22000050
    ldr r2, =LINNET_PAYLOAD_BYTES
    mov r3, r1
    adr r4, trampoline
    ldr r5, =0x22028000
    mov r6, r5
    mov r7, #(trampoline_end-trampoline)
1:  ldrb r8, [r4], #1
    strb r8, [r6], #1
    subs r7, r7, #1
    bne 1b
    mov r4, #0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mcr p15, 0, r4, c7, c5, 4
    bx r5
.balign 4
trampoline:
2:  ldrb r4, [r0], #1
    strb r4, [r1], #1
    subs r2, r2, #1
    bne 2b
    mov r4, #0
    mcr p15, 0, r4, c7, c10, 4
    mcr p15, 0, r4, c7, c5, 0
    mcr p15, 0, r4, c7, c5, 4
    mov r0, #0
    bx r3
trampoline_end:
    .ltorg
.balign 16
payload:
    .incbin "monitor.bin"
