/* launchtest.c — WiFi Load's way of starting a program, without the WiFi.
 *
 * WiFi Load on the first Zero received an image whole (CRC right) and the screen went black
 * (2026-12-18). Either the start itself (the image moved over this program, the caches, the
 * jump) or the card as the radio leaves it for the next program's driver. This reads the image
 * from the card, never touches the radio, and starts it exactly as load.c does: if the image
 * comes up, the start is right and the radio's leftovers are what is wrong. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "uvm2_pitrex_cpu.h"
#include "uvm2_pitrex.h"
#include "baremetal/pi_support.h"
#include "baremetal/globalVars.h"
#include "sdio.h"

uint32_t uvm2_now_us(void);
void load_tramp_launch(const void *buf, uint32_t bytes);     /* load.c's start, shared */

#ifndef IMAGE_PATH
#define IMAGE_PATH  "piZero1/radio.img"
#endif
#define LED_PIN     47              /* the Zero W's ACT LED, lit when low (load.c lights it) */
#define IMAGE_MAX   0x1000000u
#define PIECE       65536u
#define SHOW_US     2000000u
#define LEFT        (-115)
#define SCALE       3
#define BRIGHT      0x70

static void show(const char *a, const char *b)
{
    uvm2_draw_intensity(BRIGHT);
    uvm2_print_text(LEFT, 40, a, SCALE, BRIGHT);
    if (b) uvm2_print_text(LEFT, 10, b, SCALE, BRIGHT);
    uvm2_frame_end();
    uvm2_frame_begin();
}

int main(void)
{
    char line[40];
    uvm2_sd_file f = {0};
    uint8_t *buf = malloc(IMAGE_MAX);
    uint32_t got = 0, n;
    if (!buf || !uvm2_sd_open(IMAGE_PATH, &f)) {
        for (;;) show("LAUNCH TEST", buf ? "NO " IMAGE_PATH : "NO MEMORY");
    }
    while (got < IMAGE_MAX && (n = uvm2_sd_next(&f, buf + got, PIECE)) > 0) got += n;
    uvm2_sd_close(&f);
    snprintf(line, sizeof line, "READ %lu BYTES", (unsigned long)got);
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < SHOW_US) show("LAUNCH TEST", line);
    sdio_gpio_out(LED_PIN, 1);          /* an output, dark: the mover lights it */
    load_tramp_launch(buf, got);
    for (;;) show("LAUNCH TEST", "CAME BACK?");
}
