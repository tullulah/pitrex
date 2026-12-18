@ wrap.S — a start-up stub wifipush.py --wrap puts in front of an image.
@
@ WHY. WiFi Load's first version (the one on the card) moves the received image to 0x8000
@ and jumps without emptying the instruction cache afterwards: the few lines it ran last
@ still hold ITS code for those addresses, and an image that is not that same loader would
@ execute them. This stub is what such a loader starts instead: it runs at 0x8000 (addresses
@ the loader's last instructions are nowhere near), copies a mover out of the way, and the
@ mover puts the real image at 0x8000, empties the instruction cache and the branch
@ predictor, and starts it with the r0-r2 it was given.
@
@ Layout: [stub][mover][length word][the image]. wifipush.py writes the length word.
.arm
.global _start
_start:
    mov  r8, r0
    mov  r9, r1
    mov  r10, r2
    adr  r0, mover
    ldr  r1, =MOVER_AT
    mov  r2, #(mover_end - mover)
1:  ldr  r12, [r0], #4
    str  r12, [r1], #4
    subs r2, r2, #4
    bgt  1b
    adr  r0, image
    ldr  r1, length
    ldr  r3, =MOVER_AT
    bx   r3
.ltorg
mover:
    mov  r3, #0x8000
1:  ldr  r12, [r0], #4
    str  r12, [r3], #4
    subs r1, r1, #4
    bgt  1b
    mov  r12, #0
    mcr  p15, 0, r12, c7, c5, 0     @ ICIALLU
    mcr  p15, 0, r12, c7, c5, 6     @ BPIALL
    dsb
    isb
    mov  r0, r8
    mov  r1, r9
    mov  r2, r10
    mov  r3, #0x8000
    bx   r3
mover_end:
length:
    .word 0
image:
.equ MOVER_AT, 0x3900000            @ free memory below the kernel's park code (0x3b00000)
