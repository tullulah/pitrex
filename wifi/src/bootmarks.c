/* bootmarks.c — WiFi Load only: the Pi's LED says how far a start got (load.h). */
#include <stdint.h>
#include "uvm2_pitrex.h"
#include "baremetal/pi_support.h"
#include "sdio.h"
#include "load.h"

/* THE KERNEL'S START, with the Pi's own LED around the card's mount (this definition is
 * taken instead of the library's, bareMetalMain.c, which does the same without the LED).
 * A program started over the network has no other way to say how far it got before its
 * first picture: LED lit and staying lit = it never came back from mounting the card. */
#include "baremetal/ff.h"
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define LED_PIN 29                              /* the Zero 2 W's: lit when low */
#else
#define LED_PIN 47                              /* the Zero W's ACT LED: lit when low */
#endif
void sys_time_init(void);
uint32_t uvm2_now_us(void);
#define MARK_GAP_US 1000000u
int runtime_main(int argc, char *argv[]) __asm__("main");
void kernelMain(unsigned int r0, unsigned int r1, unsigned int atags)
{
    (void)r0; (void)r1; (void)atags;
    /* lit through the card's power request, dark for a second, lit through the mount: a
     * start that hangs in one of them stays lit, and whether the dark second came first says
     * which (Zero 1, 2026-12-18: images started after WiFi stayed lit here) */
    sdio_gpio_out(LED_PIN, 0);
    sys_time_init();
    (void)lib_bcm2835_vc_set_power_state(BCM2835_VC_POWER_ID_SDCARD, BCM2835_VC_SET_POWER_STATE_ON_WAIT);
    sdio_gpio_out(LED_PIN, 1);
    { const uint32_t t0 = uvm2_now_us(); while ((uint32_t)(uvm2_now_us() - t0) < MARK_GAP_US) { } }
    sdio_gpio_out(LED_PIN, 0);
    f_mount(&fat_fs, (const TCHAR *)"", (BYTE)1);
    sdio_gpio_out(LED_PIN, 1);
    for (;;) runtime_main(0, 0);
}

/* Two more marks on the way to the first picture (the runtime's hook, and load_mark_main
 * from the program's main): lit again = the bus, the drawing and the romset are set up and
 * core 1 is about to start; dark again = the program's own main has begun. */
static void mark(int lit)
{
    sdio_gpio_out(LED_PIN, !lit);       /* (too quick to count by eye: what matters is how it ENDS) */
}
void uvm2_pitrex_before_core1(void) { mark(1); }    /* 2nd time lit: about to start core 1 */
void uvm2_game_settings(void) { mark(0); }          /* dark: core 1 is alive and in its loop */
void load_mark_main(void) { mark(1); }              /* 3rd time lit: the program's main */
void load_mark_drawn(void) { mark(0); }             /* dark: its first picture is out */

