/* netmon_client.h — core 0's side of the resident network monitor (netmon.h): the menu
 * starts it and gives it its orders; any program may write log lines and must serve its
 * requests. A program's makefile includes client.mk (sources, and the linker's --wrap of
 * the card's disk access: the card is on the Pi's other controller while the radio has the
 * first). A program built so is started with the network left up, and finds it up. */
#ifndef NETMON_CLIENT_H
#define NETMON_CLIENT_H
#include <stdint.h>
#include "netmon.h"

int  netmon_alive(void);            /* core 2 is running the monitor */
/* piZero2/netmon.bin read to its place and core 2 started in it, once per power-on. 1 if
 * the monitor is alive after it. */
int  netmon_start(void);
/* config/wifi.cfg and the chip's files handed over, the card moved off the radio's
 * controller, and the order to join. 1 if the order went; NETMON->state says the rest. */
int  netmon_reload(void);           /* the monitor's image again from the card; the network is down after it */
int  netmon_go(void);
/* The radio off and the card back where a program without any of this expects it. */
void netmon_stop(void);
/* Bluetooth on or off (netmon_client.c), and its configuration, config/bt.cfg. Writing
 * the configuration also gives the monitor the picks at once. */
struct netmon_bt_config { int autostart; struct netmon_bt_choice controller, audio; };
int  netmon_bt(int on, int now);
void netmon_bt_config_read(struct netmon_bt_config *c);
int  netmon_bt_config_write(const struct netmon_bt_config *c);
/* Every frame: writes a received file to the card, starts a received image. */
void netmon_poll(void);
void netlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* config/wifi.cfg's "autoconnect" line; the setter rewrites the file with that line changed. */
int  netmon_autoconnect(void);
int  netmon_set_autoconnect(int on);
/* The image carries this client: it can be started with the radio on. */
int  netmon_image_aware(const void *image, uint32_t bytes);
extern char netmon_client_error[64];    /* why netmon_start or netmon_go said 0 */
#ifdef NETMON_LOCAL
/* THE FIRST ZERO (local.h): the monitor is resident as on the Zero 2 and runs in the
 * program's netmon_poll. Before another program starts, one of these: */
void netmon_park(void);             /* it links this too: the radios stay on, what is connected stays connected */
void netmon_quit(void);             /* it does not: both radios off, the card back */
#endif
#endif
