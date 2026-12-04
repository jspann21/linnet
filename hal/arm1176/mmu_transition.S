.syntax unified
.cpu arm1176jzf-s
.arm
.text
.global ln_arm1176_mmu_disable_transition
.type ln_arm1176_mmu_disable_transition,%function
/* Caller masks IRQ/FIQ. Save callee state before cleaning; there must be no
 * data store between clean+invalidate and the cache/MMU-off control write.
 * Identity mappings keep instruction and stack addresses unchanged. */
ln_arm1176_mmu_disable_transition:
    push {r4,lr}
    mov r4,#0
    mcr p15,0,r4,c7,c14,0
    mcr p15,0,r4,c7,c10,4
    mcr p15,0,r0,c1,c0,0
    mcr p15,0,r4,c7,c5,4
    mcr p15,0,r4,c8,c7,0
    mcr p15,0,r4,c7,c5,0
    mcr p15,0,r4,c7,c5,6
    mcr p15,0,r1,c2,c0,0
    mcr p15,0,r2,c2,c0,2
    mcr p15,0,r3,c3,c0,0
    mcr p15,0,r4,c7,c10,4
    mcr p15,0,r4,c7,c5,4
    pop {r4,pc}
.size ln_arm1176_mmu_disable_transition,.-ln_arm1176_mmu_disable_transition
