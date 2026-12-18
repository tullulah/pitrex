/* core2probe.c — can a third core be taken and kept across the launch of another program?
 *
 * The step before a resident monitor (network, later Bluetooth) on a core of its own. The
 * board library leaves cores 2 and 3 in a loop of its start-up (baremetalEntry_7.S,
 * isCore2: count, wfe, again), in supervisor mode, with no memory map and no caches. Here:
 *
 *   first run   (in fact they never get there: they wait in the Pi's own start-up stub for
 *               an address in their mailbox, see main) core 2 is handed a stub copied to
 *               PROBE_CODE, far above any program; the stub gives the core a stack, the memory map every program shares (the
 *               table at 0x4000), its caches, and counts in PROBE_BLOCK for ever.
 *   later runs  (this same program sent again with tools/wifipush.py, or any other) find
 *               the block's mark and say whether the count still moves: the core outlived
 *               the launch.
 *
 * Everything is said over the network (tools/wifilog.py).
 */
#include <stdint.h>
#include <string.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "baremetal/globalVars.h"
#include "netsvc.h"

#define PROBE_BLOCK 0x06000000u         /* mark, count, the control bits the stub turns on */
#define PROBE_CODE  0x06001000u
#define PROBE_MARK  0x32524f43u         /* "COR2" */
#define SCTLR_ON    0x1805u             /* pi_support.h's MMU_MODE on this board: MMU, both caches, prediction */
#define TTBR0_VALUE 0x4059u             /* the table at 0x4000, write-back inner and outer (pi_support.c) */

extern const uint32_t probe_stub[], probe_stub_end[];
__asm__(".pushsection .text.probe_stub,\"ax\",%progbits\n"
        ".arm\n.align 2\n.global probe_stub\nprobe_stub:\n"
        "    mrs  r5, cpsr\n"                          /* the mode the core arrives in: said below */
        "    and  r12, r5, #0x1f\n"
        "    cmp  r12, #0x1a\n"                        /* hypervisor (the Pi's own stub leaves it so): */
        "    bne  2f\n"                                /* down to supervisor, as the library's start does */
        "    bic  r12, r5, #0x1f\n"
        "    orr  r12, r12, #0xd3\n"
        "    msr  spsr_cxsf, r12\n"
        "    add  lr, pc, #4\n"
        "    .word 0xE12EF30E\n"                       /* msr ELR_hyp, lr */
        "    .word 0xE160006E\n"                       /* eret */
        "2:  cpsid if\n"
        "    ldr  sp, =" "0x03f60000" "\n"              /* __svc_stack_top2 (globalVars.h) */
        "    mrc  p15, 0, r0, c1, c0, 1\n"              /* in the coherent group, as the others */
        "    orr  r0, r0, #0x40\n"
        "    mcr  p15, 0, r0, c1, c0, 1\n"
        "    mov  r0, #1\n"
        "    mcr  p15, 0, r0, c3, c0, 0\n"              /* domain 0: client */
        "    mov  r0, #0\n"
        "    mcr  p15, 0, r0, c2, c0, 2\n"              /* always TTBR0 */
        "    ldr  r0, =0x4059\n"
        "    mcr  p15, 0, r0, c2, c0, 0\n"
        "    isb\n"
        "    mov  r0, #0\n"
        "    mcr  p15, 0, r0, c7, c5, 0\n"
        "    mcr  p15, 0, r0, c7, c5, 6\n"
        "    mcr  p15, 0, r0, c8, c7, 0\n"
        "    dsb\n"
        "    isb\n"
        "    mov  r4, #0x06000000\n"
        "    mrc  p15, 0, r0, c1, c0, 0\n"
        "    ldr  r1, [r4, #8]\n"
        "    orr  r0, r0, r1\n"
        "    mcr  p15, 0, r0, c1, c0, 0\n"
        "    isb\n"
        "    mrc  p15, 0, r0, c1, c0, 0\n"
        "    str  r0, [r4, #12]\n"                      /* what the control register reads back */
        "    mrc  p15, 0, r0, c0, c0, 5\n"
        "    str  r0, [r4, #16]\n"                      /* which core says so */
        "    str  r5, [r4, #20]\n"
        "1:  ldr  r0, [r4, #4]\n"
        "    add  r0, r0, #1\n"
        "    str  r0, [r4, #4]\n"
        "    b    1b\n"
        "    .ltorg\n"
        ".global probe_stub_end\nprobe_stub_end:\n"
        ".popsection\n");

static volatile uint32_t *const blk = (volatile uint32_t *)PROBE_BLOCK;

static void to_memory(const void *p, uint32_t n)        /* core 2 reads RAM, not this core's cache */
{
    for (uintptr_t a = (uintptr_t)p & ~63u; a < (uintptr_t)p + n; a += 64)
        __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a));      /* DCCMVAC */
    __asm__ volatile("dsb\n isb");
}

static void wait_ms(uint32_t ms)
{
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < ms * 1000u; ) netsvc_poll();
}

static void progress(const char *text)
{
    (void)text;
    uvm2_draw_intensity(0x70);
    uvm2_print_text(-100, 20, "CORE 2 PROBE", 4, 0x70);
    uvm2_print_text(-100, 0, "NETWORK", 4, 0x70);
    uvm2_frame_end();
    uvm2_frame_begin();
}

int main(void)
{
    for (int i = 0; i < 100; i++) progress(0);  /* two seconds of picture before anything of the network exists */
    const int up = netsvc_start(progress);      /* drawing from before the network, as a game does */
    wait_ms(3000);
    netlog("core2probe: network %d", up);

    const volatile uint32_t *entered = (const volatile uint32_t *)CORE2_ENTERED;
    netlog("core2probe: CORE2_ENTERED %lu  CORE2_STATE %lu  CORE3_ENTERED %lu", (unsigned long)entered[0],
           (unsigned long)*(volatile uint32_t *)CORE2_STATE, (unsigned long)*(volatile uint32_t *)CORE3_ENTERED);

    uint32_t alive = 0;
    if (blk[0] == PROBE_MARK) { const uint32_t a0 = blk[1]; wait_ms(100); alive = blk[1] != a0; }
    if (alive) {
        const uint32_t a = blk[1];
        wait_ms(100);
        const uint32_t b = blk[1];
        netlog("core2probe: A CORE WAS ALREADY TAKEN: count %lu, %lu more in 100 ms -> %s", (unsigned long)a,
               (unsigned long)(b - a), b != a ? "IT OUTLIVED THE LAUNCH" : "but it stands still");
        netlog("core2probe: its control register %08lx, its MPIDR %08lx", (unsigned long)blk[3], (unsigned long)blk[4]);
    } else {
        /* CORES 2 AND 3 NEVER REACHED THE LIBRARY'S START (CORE2_ENTERED stays 0, 2026-12-07):
         * they are still where the Pi's own start-up stub left them, waiting for an address
         * in their mailbox 3 -- which is how the library starts core 1 (startCore1). */
        volatile uint32_t *const set = (volatile uint32_t *)(0x4000008Cu + 0x10u * 2u);
        volatile uint32_t *const clr = (volatile uint32_t *)(0x400000CCu + 0x10u * 2u);
        const uint32_t n = (uint32_t)((const char *)probe_stub_end - (const char *)probe_stub);
        netlog("core2probe: core 2's mailbox before: %08lx (0 = it waits for an address)", (unsigned long)*clr);
        memcpy((void *)PROBE_CODE, probe_stub, n);
        blk[1] = 0; blk[2] = SCTLR_ON; blk[3] = 0; blk[4] = 0; blk[5] = 0;
        blk[0] = PROBE_MARK;
        to_memory((void *)PROBE_CODE, n);
        to_memory((void *)PROBE_BLOCK, 32);
        *set = PROBE_CODE;
        __asm__ volatile("dsb\n sev");
        wait_ms(200);
        netlog("core2probe: its mailbox after: %08lx (0 = it took the address)", (unsigned long)*clr);
        const uint32_t a = blk[1];
        wait_ms(100);
        const uint32_t b = blk[1];
        netlog("core2probe: count %lu, %lu more in 100 ms -> %s", (unsigned long)a, (unsigned long)(b - a),
               b != a ? "CORE 2 RUNS THE STUB" : "nothing");
        netlog("core2probe: its control register %08lx, its MPIDR %08lx, it arrived with CPSR %08lx", (unsigned long)blk[3],
               (unsigned long)blk[4], (unsigned long)blk[5]);
    }
    for (uint32_t last = 0;;) {
        uvm2_draw_intensity(0x70);
        uvm2_print_text(-100, 20, "CORE 2 PROBE", 4, 0x70);
        uvm2_print_text(-100, 0, blk[0] == PROBE_MARK ? "TAKEN" : "NOT TAKEN", 4, 0x70);
        uvm2_frame_end();
        uvm2_frame_begin();
        netsvc_poll();
        const uint32_t now = uvm2_now_us();
        if (now - last > 2000000u) {
            static uint32_t prev;
            const uint32_t c = blk[1];
            last = now;
            netlog("core2probe: count %lu (+%lu in 2 s)", (unsigned long)c, (unsigned long)(c - prev));
            prev = c;
        }
    }
}
