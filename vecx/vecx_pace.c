/* vecx_pace.c -- the emulated program's own pace, where it is slower than the picture's.
 *
 * A Vectrex program sets how often it goes round (the BIOS's Vec_Rfrsh, timer 2): nearly all 50
 * times a second, Bedlam 30. The SDK shows pictures at the refresh of the settings, so Bedlam
 * could run two thirds too fast. Here its period rules, and the SDK fills it with the picture again:
 *   two cores   core 1 redraws the last list by itself; this one waits for the program's time
 *   one core    the period is handed to the SDK, which draws the list as often as fits
 * Only for a program clearly slower than the refresh: one that now and then needs a little more
 * than its 50th keeps the steady refresh it has always been shown at. */
#include <stdint.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"

enum { SLOWER_NUM = 6, SLOWER_DEN = 5,        /* "clearly slower": a fifth */
       NATIVE = UVM2_BUS_HZ / 50,             /* the BIOS's own refresh */
       LONGEST = 4 };                         /* refreshes: a start-up, a pause; not a pace */

void vecx_pace(uint32_t period)
{
    if (!uvm2_pacer_cycles) uvm2_pacer_cycles = NATIVE;       /* REFRESH MAX: the console has a pace of its own */
#ifdef UVM2_DUAL_CORE
    static uint32_t s_next;
    const uint32_t base = uvm2_pacer_cycles;
#else
    static uint32_t base, s_set;
    if (uvm2_pacer_cycles != s_set) base = uvm2_pacer_cycles;        /* the settings' own */
#endif
    const int slow = period >= base * SLOWER_NUM / SLOWER_DEN;
    if (period > base * LONGEST) period = base * LONGEST;
#ifdef UVM2_DUAL_CORE
    const uint32_t now = uvm2_now_us(), us = (uint32_t)((uint64_t)period * 1000000u / UVM2_BUS_HZ);
    if (slow && (int32_t)(s_next - now) > 0 && s_next - now <= us) {
        while ((int32_t)(s_next - uvm2_now_us()) > 0) ;
        s_next += us;
    } else s_next = now + us;
#else
    s_set = slow ? period : base;
    uvm2_pacer_cycles = s_set;
#endif
}
