/* netsvc.h — the network inside a program: its log lines out, a new image in.
 *
 *   netsvc_start()   once, early: reads config/wifi.cfg and the chip's firmware from the
 *                    card, joins the network, gets an address. Takes about ten seconds;
 *                    `progress` (may be null) is called with a short text as it goes, for
 *                    the program to draw. 1 = on the network.
 *   netsvc_poll()    once a frame: the driver's turn. Sends what netlog queued, takes what
 *                    tools/wifipush.py sends (an image starts as soon as it is whole) and
 *                    answers its memory reads and writes.
 *   netlog()         printf to tools/wifilog.py on the Mac (UDP broadcast, port 6810).
 *                    Callable before and without the network: lines wait in a ring, and
 *                    the oldest are lost when it fills. Core 0 only.
 *
 * The card stays usable (sdmux.c); the program must be linked with net.mk's flags.
 */
#ifndef WIFI_NETSVC_H
#define WIFI_NETSVC_H
#include <stdint.h>
int  netsvc_start(void (*progress)(const char *text));
/* The same without waiting: the card is moved to the Pi's other controller (sdhost.c) and
 * the joining goes on inside netsvc_poll, a little each frame; netsvc.up and netsvc.stage
 * say how far it is. The program may use the card meanwhile. 1 if it began. */
int  netsvc_begin(void);
/* The radio off and the card back with the board library, as a program without the
 * network expects to find them. Nothing of the network can be used after it in this run. */
void netsvc_stop(void);
/* config/wifi.cfg's "autoconnect" line (autoconnect=true): whether the menu joins the
 * network when the console starts. The setter writes the file again with that line
 * changed (or added) and every other line as it was; 1 if written. Neither may be called
 * between a start and a stop. */
int  netsvc_autoconnect(void);
int  netsvc_set_autoconnect(int on);
void netsvc_poll(void);
void netlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
struct netsvc_state {
    int      started;               /* 1 between a start (or begin) and netsvc_stop */
    int      up;                    /* 1 once there is an address */
    char     stage[48];             /* the last step, as text */
    char     error[64];             /* why it stopped, if it did */
    uint32_t poll_us_last, poll_us_max;   /* what netsvc_poll costs the frame */
    uint32_t log_lost;              /* bytes of log dropped for want of room */
};
extern struct netsvc_state netsvc;
#define NETLOG_PORT 6810
#endif
