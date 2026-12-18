/* sdmux.h — the SD card and the WiFi chip taking turns on the one controller both drivers use. */
#ifndef WIFI_SDMUX_H
#define WIFI_SDMUX_H
#include <stdint.h>
void sd_mux_capture_sd(void);       /* the card is mounted and WiFi has not touched the controller yet */
void sd_mux_wifi_up(void);          /* from here every disk access borrows the controller and gives it back */
int  sd_mux_card_to_sdhost(void);   /* the card to the Pi's other controller (before or after WiFi comes up); 1 if it took */
void sd_mux_release(void);          /* the network is going away: disk access back to the board library */
extern uint32_t sd_mux_turns;       /* disk accesses that borrowed it */
int  sd_mux_on_sdhost(void);       /* disk access is going to SDHOST */
/* when set, told of every disk access before (done -1) and after it (done 0/1), and by which
 * way: 2 SDHOST, 1 a turn on the shared controller, 0 the board library's alone */
extern void (*sd_mux_trace)(char op, uint32_t sector, uint32_t count, int way, int done);
#endif
