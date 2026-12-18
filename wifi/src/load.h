/* load.h — a program image received over the network and started (tools/wifipush.py sends). */
#ifndef WIFI_LOAD_H
#define WIFI_LOAD_H
#include <stdint.h>

#define LOAD_PORT 6809

struct load_state {
    uint32_t total, got;            /* the image's bytes: announced, received in order */
    uint32_t packets, out_of_order;
    int      status;                /* LOAD_* below */
    int      ready;                 /* whole and checked: the main loop calls load_launch */
    uint32_t ready_ms;
};
enum { LOAD_WAITING, LOAD_RECEIVING, LOAD_READY, LOAD_TOO_BIG, LOAD_BAD_CRC, LOAD_NOT_PARKED };
extern struct load_state load;

void load_mark_drawn(void);
void load_mark_main(void);          /* the LED mark that says main began (load.c) */
void load_init(void);               /* listens (net_udp_listen) */
void load_poll(void);               /* the program's own process, every frame: writes a SAVE to the card */
/* Starts the received image: core 1 parked, the SD card's pins given back, the image moved
 * to where programs run. Returns only if core 1 would not leave the bus. */
void load_launch(void);
void load_tramp_launch(const void *buf, uint32_t total);   /* the start alone (launchtest.c) */
const void *load_image(void);           /* the image received (load.total bytes), while load.ready */
void load_run_received(void);           /* weak: load_launch; the menu saves it and starts it as a selection */
int  load_launch_file(const char *path);    /* weak: 0; the menu starts the card's file (back only if it could not) */
int  load_launch_file_here(void);           /* weak: 0; 1 where load_launch_file does something */
#endif
