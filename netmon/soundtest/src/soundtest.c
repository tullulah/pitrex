/* soundtest — see the Makefile. Each note of a scale for 400 ms, as a game would make it:
 * uvm2_jack_space() says how many samples to render now, uvm2_jack_write() takes them. */
#include <stdint.h>
#include <stdio.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_jack.h"
#include "uvm2_pitrex_sound.h"
#include "uvm2_pitrex_pad.h"
#include "uvm2_input.h"
#include "netmon_client.h"

uint32_t uvm2_now_us(void);
extern volatile uint8_t  uvm2_cached_buttons;       /* uvm2_core1.c */
extern volatile uint32_t uvm2_cached_axes;

int main(void)
{
    static const uint16_t hz[8] = { 262, 294, 330, 349, 392, 440, 494, 523 };
    const int jack = uvm2_jack_init();
    uint32_t t = 0, written = 0, last_log = 0, frames = 0, axes = 0;
    uint8_t buttons = 0xFF;
    netlog("soundtest: jack %d", jack);
    for (;;) {
        int n = uvm2_jack_space();
        while (n > 0) {
            int16_t s[64];
            const int k = n > 64 ? 64 : n;
            for (int i = 0; i < k; i++, t++) {
                const uint32_t period = UVM2_JACK_RATE / hz[t / (UVM2_JACK_RATE * 2u / 5u) & 7u], at = t % period;
                const int32_t tri = (int32_t)(at * 2u < period ? at * 4u : (period - at) * 4u) - (int32_t)period;
                s[i] = (int16_t)(tri * 8000 / (int32_t)period);
            }
            uvm2_jack_write(s, k);
            written += (uint32_t)k;
            n -= k;
        }
        const struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
        const int bt = p->magic == UVM2_PITREX_SOUND_MAGIC && p->on;
        char line[32];
        uvm2_draw_intensity(0x70);
        uvm2_print_text(-100, 40, "SOUND TEST", 4, 0x70);
        uvm2_print_text(-100, 15, bt ? "TO BLUETOOTH" : "TO THE SPEAKER", 4, 0x70);
        snprintf(line, sizeof line, "QUEUED %d", uvm2_jack_queued());
        uvm2_print_text(-100, -10, line, 4, 0x70);
        {   /* the controller: what the port holds, and what a game gets through the SDK's input */
            const struct uvm2_pitrex_pad *c = UVM2_PITREX_PAD;
            const int pad = c->magic == UVM2_PITREX_PAD_MAGIC && c->on == 1;
            snprintf(line, sizeof line, pad ? "PAD %05lX" : "NO PAD", (unsigned long)c->buttons);
            uvm2_print_text(-100, -35, line, 4, 0x70);
            snprintf(line, sizeof line, "BTN %X X %d Y %d", (unsigned)(~buttons & 15u), (int)(int8_t)(axes >> 24), (int)(int8_t)(axes >> 16));
            uvm2_print_text(-100, -60, line, 4, 0x70);
        }
        uvm2_frame_end();
        axes = uvm2_cached_axes;            /* THE BEAM'S CORE READS THE CONSOLE'S BUS, between its frames, and leaves it here:
                                             * reading it from this core hung the console (2026-12-07, twice) */
        buttons = uvm2_cached_buttons;
        uvm2_frame_begin();
        netmon_poll();
        frames++;
        const uint32_t now = uvm2_now_us();
        if (now - last_log >= 2000000u) {
            netlog("soundtest: %s, written %lu (%lu a second), queued %d, frames %lu", bt ? "bluetooth" : "speaker",
                   (unsigned long)written, (unsigned long)(written * 1000000ull / (now - last_log)), uvm2_jack_queued(), (unsigned long)frames);
            written = 0; frames = 0; last_log = now;
        }
    }
}
