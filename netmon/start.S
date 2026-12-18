/* start.S — core 2 arrives here (NETMON_ENTRY) from the Pi's own start-up stub, in
 * hypervisor mode, with no stack, no memory map and no caches. It is given all three, as
 * every program's cores have them (the table at 0x4000 is shared), and then waits for the
 * order to go: each go runs the C side from nothing (its .data as it was built, its .bss
 * clear), so stopping and starting again is a clean start. */
    .section .start, "ax", %progbits
    .arm
    .global _start
_start:
    mrs  r5, cpsr
    and  r12, r5, #0x1f
    cmp  r12, #0x1a                     /* hypervisor: down to supervisor, as the library's start does */
    bne  1f
    bic  r12, r5, #0x1f
    orr  r12, r12, #0xd3
    msr  spsr_cxsf, r12
    add  lr, pc, #4
    .word 0xE12EF30E                    /* msr ELR_hyp, lr */
    .word 0xE160006E                    /* eret */
1:  cpsid if
    ldr  sp, =__stack_top
    mrc  p15, 0, r0, c1, c0, 1          /* in the coherent group, as the other cores */
    orr  r0, r0, #0x40
    mcr  p15, 0, r0, c1, c0, 1
    mrc  p15, 0, r0, c1, c0, 2          /* the FPU: the C library's memcpy uses it */
    orr  r0, r0, #0x00f00000
    mcr  p15, 0, r0, c1, c0, 2
    isb
    mov  r0, #0x40000000
    vmsr fpexc, r0
    mov  r0, #0
    vmsr fpscr, r0
    mov  r0, #1
    mcr  p15, 0, r0, c3, c0, 0          /* domain 0: client */
    mov  r0, #0
    mcr  p15, 0, r0, c2, c0, 2          /* always TTBR0 */
    ldr  r0, =0x4059                    /* the table at 0x4000, as pi_support.c sets it */
    mcr  p15, 0, r0, c2, c0, 0
    isb
    mov  r0, #0
    mcr  p15, 0, r0, c7, c5, 0
    mcr  p15, 0, r0, c7, c5, 6
    mcr  p15, 0, r0, c8, c7, 0
    dsb
    isb
    mrc  p15, 0, r0, c1, c0, 0
    ldr  r1, =0x1805                    /* MMU, both caches, prediction (pi_support.h, MMU_MODE) */
    orr  r0, r0, r1
    mcr  p15, 0, r0, c1, c0, 0
    isb
    /* the few instructions core 2 waits in while its image is replaced, outside the image */
    adr  r0, park
    ldr  r1, =0x0600F000                /* NETMON_PARK */
    mov  r2, #(park_end - park)
5:  ldr  r3, [r0], #4
    str  r3, [r1], #4
    subs r2, r2, #4
    bgt  5b
    mov  r0, #0
    ldr  r1, =0x0600FFF8                /* NETMON_PARK_GO: nobody has said go */
    str  r0, [r1]
    ldr  r1, =0x0600F000
    mcr  p15, 0, r1, c7, c11, 1         /* that line from the data cache to where instructions are fetched from */
    mov  r0, #0
    mcr  p15, 0, r0, c7, c5, 0
    dsb
    isb
    /* the first time: keep .data as it was built */
    ldr  r0, =__data_start
    ldr  r1, =__data_end
    ldr  r2, =__data_keep
2:  cmp  r0, r1
    ldrlo r3, [r0], #4
    strlo r3, [r2], #4
    blo  2b
again:
    ldr  sp, =__stack_top
    bl   netmon_wait_go                 /* marks the table and returns when core 0 says go */
    ldr  r0, =__data_start
    ldr  r1, =__data_end
    ldr  r2, =__data_keep
3:  cmp  r0, r1
    ldrlo r3, [r2], #4
    strlo r3, [r0], #4
    blo  3b
    ldr  r0, =__bss_start
    ldr  r1, =__bss_end
    mov  r3, #0
4:  cmp  r0, r1
    strlo r3, [r0], #4
    blo  4b
    bl   netmon_main                    /* returns when told to stop */
    b    again
    .ltorg
/* Copied to NETMON_PARK: wait for the word at NETMON_PARK_GO, then start whatever image is
 * at NETMON_ENTRY now. No literals: it runs from another address. */
    .align 6
park:
    movw r0, #0xFFF8
    movt r0, #0x0600
1:  ldr  r1, [r0]
    cmp  r1, #0
    beq  1b
    mov  r1, #0
    str  r1, [r0]
    mcr  p15, 0, r1, c7, c5, 0
    mcr  p15, 0, r1, c7, c5, 6
    dsb
    isb
    movw r0, #0x0000
    movt r0, #0x0601
    bx   r0
park_end:
