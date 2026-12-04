.syntax unified
.cpu arm1176jzf-s
.arm
.text
.macro interrupt name,handler,capture=0
.section .text.\name,"ax",%progbits
.global \name
.type \name,%function
\name:
    sub lr, lr, #4
    stmdb sp!, {r0-r3,r12,lr}
    mrs r0, spsr
    stmdb sp!, {r0,r1}
    .if \capture
    ldr r0,[sp,#28]
    ldr r1,[sp]
    .endif
    bl \handler
    ldmia sp!, {r0,r1}
    msr spsr_cxsf, r0
    ldmia sp!, {r0-r3,r12,pc}^
.size \name,.-\name
.endm
interrupt ln_s5l8720_irq_entry,ln_core_irq_dispatch
#ifdef LINNET_N58_NATIVE_STORAGE_CANDIDATE
interrupt ln_s5l8720_fiq_entry,ln_n58_watchdog_fiq_at,1
#else
interrupt ln_s5l8720_fiq_entry,ln_core_watchdog_fiq
#endif
