/* sdio.h — the Pi's Arasan controller (EMMC) routed to the on-board WiFi chip, polled.
 * Register use and the order of bring-up follow Plan 9's bcm/emmc.c and ether4330.c
 * (Richard Miller); nothing of theirs is compiled here. */
#ifndef WIFI_SDIO_H
#define WIFI_SDIO_H
#include <stdint.h>

/* Hands GPIO 34-39 to the controller (and takes 48-53, the card's, off it), resets it and
 * starts its clock at 400 kHz. After this the SD card cannot be read. Returns the base
 * clock the firmware reports, in Hz. */
uint32_t sdio_host_init(void);
/* One command. 1 if it completed; *resp is the 32-bit response. On failure *resp is the
 * controller's interrupt register (bit 16 = no answer in time). */
int sdio_cmd(uint32_t index, uint32_t arg, uint32_t *resp);
/* CMD52, one byte of function `fn` at `addr`. -1 on failure. */
int sdio_rd(int fn, uint32_t addr);
int sdio_wr(int fn, uint32_t addr, int data);
/* CMD53, `len` bytes (at most 64, a multiple of 4) read from one address. 1 if it went. */
int sdio_rd_ext(int fn, uint32_t addr, uint8_t *dst, uint32_t len);
uint32_t sdio_gpio_fsel(int pin);       /* the pin's function field, 0-7 */
int      sdio_gpio_level(int pin);
void     sdio_gpio_out(int pin, int level);
void sdio_card_keep(void);          /* remember the card's controller settings (before a WiFi driver takes it) */
void sdio_card_back(void);          /* the card's pins AND the controller's settings back, as before sdio_host_init */
void sdio_pins_to_card(void);       /* WiFi off the controller, the SD card back on it */
void sdio_gpio_fn(int pin, uint32_t fn);     /* a pin's function select (0 in, 1 out, 4 ALT0, 7 ALT3) */
void sdio_gpio_pullup(int pin);
#endif
