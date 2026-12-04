.syntax unified
.cpu arm1176jzf-s
.arm
.section .rodata.development_enter,"a",%progbits
.balign 4
.global ln_n58_development_enter_begin,ln_n58_development_enter_end
/* r0=staged payload, r1=bytes, r2=entry, r3=expected CRC. No SDRAM code or
 * stack may execute after the first store to the resident image. */
ln_n58_development_enter_begin:
    msr cpsr_c,#0xd3
    ldr sp,=0x2202bff0
    mov r6,r2
    mov r7,r1
    mov r8,r3
    mov r4,#0x08000000
1:  ldrb r5,[r0],#1
    strb r5,[r4],#1
    subs r1,r1,#1
    bne 1b
    mov r0,#0x08000000
    mov r1,r7
    bl checksum
    cmp r0,r8
    bne failed
    ldr r4,=0x09fff100
    mov r0,#1
    str r0,[r4,#48]
    mov r0,#0
    mcr p15,0,r0,c7,c10,4
    mcr p15,0,r0,c7,c5,0
    mcr p15,0,r0,c7,c5,6
    mcr p15,0,r0,c7,c5,4
    bx r6
failed:
    ldr r4,=0x09fff180
    ldr r0,[r4]
    ldr r1,=0x3142464e
    cmp r0,r1
    bne reset
    ldr r0,[r4,#4]
    ldr r2,=0x22000050
    cmp r0,r2
    bne reset
    ldr r1,[r4,#8]
    cmp r1,#4
    blo reset
    ldr r2,=0xffb0
    cmp r1,r2
    bhi reset
    ldr r8,[r4,#12]
    ldr r6,[r4,#16]
    tst r6,#3
    bne reset
    sub r2,r6,r0
    sub r3,r1,#4
    cmp r2,r3
    bhi reset
    bl checksum
    cmp r0,r8
    bne reset
    adr lr,reset
    bx r6
reset:
    ldr r0,=0x3c800000
    mov r1,#0x100000
    str r1,[r0]
2:  b 2b
checksum:
    mvn r2,#0
    ldr r12,=0xedb88320
3:  ldrb r3,[r0],#1
    eor r2,r2,r3
    mov r3,#8
4:  movs r2,r2,lsr #1
    eorcs r2,r2,r12
    subs r3,r3,#1
    bne 4b
    subs r1,r1,#1
    bne 3b
    mvn r0,r2
    bx lr
    .ltorg
ln_n58_development_enter_end:
