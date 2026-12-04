/* Native SRAM admission, preserving the resident SRAM monitor for return. */
.syntax unified
.cpu arm1176jzf-s
.arm
.section .text.start,"ax",%progbits
.global ln_n58_os_entry
ln_n58_os_entry:
    msr cpsr_c,#0xd3
    ldr sp,=0x2202bff0
    bl ln_n58_os_admit
1:  b 1b
