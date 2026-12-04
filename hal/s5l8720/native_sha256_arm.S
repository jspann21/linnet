/* SHA-256 compression for the native Nano OS on the ARM1176. All scratch is
 * on the caller's stack. The public progress and padding logic is in C. */
.syntax unified
.arm
.arch armv6
.section .text.ln_n58_sha256_compress_armv6,"ax",%progbits
.balign 4
.global ln_n58_sha256_compress_armv6
.type ln_n58_sha256_compress_armv6,%function

/* r0-r7 hold a..h; the macro arguments rotate those names for the next
 * round. r8/r9 alternate the carried b^c and new a^b for Maj.
 * r11 walks K. r10, r12 and lr are scratch. */
.macro ROUND a,b,c,d,e,f,g,h,oldxor,newxor,index,extend
 .if \extend
    ldr    r10,[sp,#(4*((\index+1)%16))]
    ldr    r12,[sp,#(4*((\index+14)%16))]
    mov    lr,r10,ror #7
    eor    lr,lr,r10,ror #18
    eor    lr,lr,r10,lsr #3
    ldr    r10,[sp,#(4*((\index+9)%16))]
    add    lr,lr,r10
    mov    r10,r12,ror #17
    eor    r10,r10,r12,ror #19
    eor    r10,r10,r12,lsr #10
    add    lr,lr,r10
    ldr    r12,[sp,#(4*\index)]
    add    lr,lr,r12
    str    lr,[sp,#(4*\index)]
 .else
    ldr    lr,[sp,#(4*\index)]
 .endif
    ldr    r12,[r11],#4
    add    \h,\h,lr
    add    \h,\h,r12
    eor    lr,\f,\g
    and    lr,lr,\e
    eor    lr,lr,\g
    add    \h,\h,lr
    eor    r10,\e,\e,ror #5
    eor    r10,r10,\e,ror #19
    add    \h,\h,r10,ror #6
    add    \d,\d,\h
    eor    \newxor,\a,\b
    and    \oldxor,\oldxor,\newxor
    eor    \oldxor,\oldxor,\b
    add    \h,\h,\oldxor
    eor    r10,\a,\a,ror #11
    eor    r10,r10,\a,ror #20
    add    \h,\h,r10,ror #2
.endm
.macro EIGHT base,extend
    ROUND r0,r1,r2,r3,r4,r5,r6,r7,r8,r9,(\base+0),\extend
    ROUND r7,r0,r1,r2,r3,r4,r5,r6,r9,r8,(\base+1),\extend
    ROUND r6,r7,r0,r1,r2,r3,r4,r5,r8,r9,(\base+2),\extend
    ROUND r5,r6,r7,r0,r1,r2,r3,r4,r9,r8,(\base+3),\extend
    ROUND r4,r5,r6,r7,r0,r1,r2,r3,r8,r9,(\base+4),\extend
    ROUND r3,r4,r5,r6,r7,r0,r1,r2,r9,r8,(\base+5),\extend
    ROUND r2,r3,r4,r5,r6,r7,r0,r1,r8,r9,(\base+6),\extend
    ROUND r1,r2,r3,r4,r5,r6,r7,r0,r9,r8,(\base+7),\extend
.endm

ln_n58_sha256_compress_armv6:
    push   {r4-r11,lr}
    sub    sp,sp,#76
    str    r0,[sp,#64]
    mov    r12,sp
    tst    r1,#3
    bne    .Lunaligned_input
    .rept 2
    ldmia  r1!,{r2-r9}
    rev    r2,r2
    rev    r3,r3
    rev    r4,r4
    rev    r5,r5
    rev    r6,r6
    rev    r7,r7
    rev    r8,r8
    rev    r9,r9
    stmia  r12!,{r2-r9}
    .endr
    b      .Linput_ready
.Lunaligned_input:
    mov    r8,#16
.Lbyte_word:
    ldrb   r2,[r1],#1
    ldrb   r3,[r1],#1
    ldrb   r4,[r1],#1
    ldrb   r5,[r1],#1
    orr    r3,r3,r2,lsl #8
    orr    r4,r4,r3,lsl #8
    orr    r5,r5,r4,lsl #8
    str    r5,[r12],#4
    subs   r8,r8,#1
    bne    .Lbyte_word
.Linput_ready:
    ldr    r11,=.Lconstants
    add    r10,r11,#256
    str    r10,[sp,#68]
    ldmia  r0,{r0-r7}
    eor    r8,r1,r2
    EIGHT  0,0
    EIGHT  8,0
.Lschedule_rounds:
    EIGHT  0,1
    EIGHT  8,1
    ldr    r10,[sp,#68]
    cmp    r11,r10
    bne    .Lschedule_rounds
    ldr    r11,[sp,#64]
    ldmia  r11,{r8-r10,r12}
    add    r0,r0,r8
    add    r1,r1,r9
    add    r2,r2,r10
    add    r3,r3,r12
    stmia  r11!,{r0-r3}
    ldmia  r11,{r8-r10,r12}
    add    r4,r4,r8
    add    r5,r5,r9
    add    r6,r6,r10
    add    r7,r7,r12
    stmia  r11,{r4-r7}
    add    sp,sp,#76
    pop    {r4-r11,pc}
.size ln_n58_sha256_compress_armv6,.-ln_n58_sha256_compress_armv6
.ltorg
.section .rodata.ln_n58_sha256_constants,"a",%progbits
.balign 4
.Lconstants:
    .word 0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5
    .word 0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174
    .word 0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da
    .word 0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967
    .word 0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85
    .word 0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070
    .word 0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3
    .word 0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
