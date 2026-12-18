/* local.c — the monitor's image on the first Pi Zero: its entry table (local.h) and what
 * start.S does for core 2 on the Zero 2: the variables as built each time a life begins. */
#include <stdint.h>
#include <string.h>
#include "local.h"
#include "uvm2_pitrex.h"
/* the image built without saying which board had the Zero 2's addresses in it: its first look
 * at the clock was a fault, and the menu started again for ever (console, 2026-12-18) */
_Static_assert(UVM2_PITREX_PERI_BASE == 0x20000000u, "the first Zero's peripherals: build with -DRASPPI=1");

extern char __data_start[], __data_end[], __data_keep[], __bss_start[], __bss_end[];
void netmon_local_take(void);           /* netsvc.c */
void netmon_local_turn(void);
void netmon_local_park(void);

/* Once, with the image just read: .data as built, kept aside. */
static void local_init(void)
{
    struct netmon_local_state *s = NETMON_LOCAL_STATE;
    memcpy(__data_keep, __data_start, (size_t)(__data_end - __data_start));
    memset(__bss_start, 0, (size_t)(__bss_end - __bss_start));
    memset((void *)s, 0, sizeof *s);
}

/* A life starts: every variable of the image as built, its heap empty (shim.c's break is
 * one of them). */
void netmon_local_fresh(void)
{
    memcpy(__data_start, __data_keep, (size_t)(__data_end - __data_start));
    memset(__bss_start, 0, (size_t)(__bss_end - __bss_start));
}

__attribute__((section(".start"), used))
const struct netmon_entry netmon_entry = {
    NETMON_ENTRY_MAGIC, local_init, netmon_local_take, netmon_local_turn, netmon_local_park,
};
