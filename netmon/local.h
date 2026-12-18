/* local.h — the monitor on the first Pi Zero: resident, as on the Zero 2, but called.
 *
 * One core, so nobody runs the monitor while a program runs: the program does. The image
 * (piZero1/netmon.bin, the same code built for this CPU) stays at the same address, with its
 * own memory, and begins with this table of functions; netmon_poll calls `turn` once or
 * twice a frame, and WiFi and Bluetooth go on in it whichever program is running. Nothing of
 * the monitor is in the program but netmon_client.c. */
#ifndef NETMON_LOCAL_H
#define NETMON_LOCAL_H
#include <stdint.h>
#include "netmon.h"

struct netmon_entry {                   /* at NETMON_ENTRY */
    uint32_t magic;                     /* NETMON_ENTRY_MAGIC */
    void (*init)(void);                 /* once, after the image is read: its variables as built */
    void (*take)(void);                 /* an order was given (order_n moved): taken before this returns */
    void (*turn)(void);                 /* the monitor's processes, each until it waits again */
    void (*park)(void);                 /* another program is about to start: no turn until it calls */
};
#define NETMON_ENTRY_MAGIC 0x4C4F4331u  /* "LOC1" */
#define NETMON_IMAGE ((const struct netmon_entry *)NETMON_ENTRY)

/* What must outlive the image's own variables, where core 2 parks on the Zero 2 (NETMON_PARK) */
struct netmon_local_state {
    volatile uint32_t alive;            /* NETMON_LOCAL_ALIVE while a life is going on (a radio is on) */
    volatile uint32_t want;             /* its NETMON_ORDER_* bits */
    volatile uint32_t seen_us;          /* the system timer at the last turn: it starts from 0 with the board */
    /* what the turns cost since the last line about it in the log */
    volatile uint32_t turns, turns_us, turn_max_us, said_us;
};
#define NETMON_LOCAL_STATE ((struct netmon_local_state *)NETMON_PARK)
#define NETMON_LOCAL_ALIVE 0x414C4956u  /* "VILA" */
#endif
