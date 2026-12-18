/* calibra — THE CONSOLE'S CALIBRATION SCREEN, as an image of its own.
 *
 * Run once: set with the controller, saved with button 4, and from then on every game picks
 * the calibration up when it starts (uvm2_draw_init calls uvm2_config_load). There is no need
 * to come back unless the console changes.
 *
 * WHY AN IMAGE OF ITS OWN AND NOT A SCREEN IN EVERY GAME: the calibration describes the
 * CONSOLE, not the game. A game that wants to offer it anyway only has to do
 * `if (!uvm2_have_calibration) uvm2_config_wizard();` — it is the same function.
 *
 * If there was a calibration already it starts from it and not from the defaults: it can be
 * touched up without starting again. */
#include <stdio.h>
#include "uvm2_draw.h"
#include "uvm2_config.h"
#include "uvm2_text.h"
#ifdef UVM2_PITREX
#include "uvm2_pitrex.h"
#endif

/* THE MESSAGES' SIZE. A character is GLYPH_APART steps of the font's grid wide and
 * uvm2_print_text's `scale` is that step in half device units; the longest line here has to
 * fit in the narrowest window a console may be set to (WIN X's lower bound in the calibration
 * screen, 8000 deflection units = 63 device units either side). */
#define GLYPH_APART    7
#define LINE_CHARS     18                       /* the longest message below */
#define TEXT_SCALE     2                        /* 18 x 7 x 2/2 = 126 units: inside +-63 */
#define TEXT_LEFT      (-(LINE_CHARS * GLYPH_APART * TEXT_SCALE / 2) / 2)
#define LINE_APART     20
#define BRIGHT         0x7F
#define DIM            0x5F
#define WELCOME_FRAMES 100
#define RESULT_FRAMES  80

static void line(int row, const char *text, int intensity)
{
    uvm2_print_text(TEXT_LEFT, 2 * LINE_APART - row * LINE_APART, text, TEXT_SCALE, intensity);
}

int main(void)
{
    uvm2_draw_init();                 /* loads the calibration, if there is one */

    /* A short welcome: whoever starts this without knowing what it is can read it. */
    for (int i = 0; i < WELCOME_FRAMES; i++) {
        uvm2_frame_begin();
        uvm2_draw_intensity(BRIGHT);
        line(0, "CALIBRATION", BRIGHT);
        line(1, "UP DOWN    CHOOSE", DIM);
        line(2, "LEFT RIGHT ADJUST", DIM);
        line(3, "BUTTON 4   SAVE", DIM);
        uvm2_frame_end();
    }

#ifdef UVM2_PITREX
    /* No probe on a PiTrex: the counters of the frames just drawn go to the card, next to
     * what start-up measured about the bus. */
    uvm2_pitrex_report();
#endif

    for (;;) {
        int ok = uvm2_config_wizard();
        for (int i = 0; i < RESULT_FRAMES; i++) {
            uvm2_frame_begin();
            uvm2_draw_intensity(BRIGHT);
            /* The message says WHAT TO DO, not only that it failed: saving overwrites in
             * place, so the file has to exist — creating it would mean touching the FAT, and
             * the card is the user's. */
            line(1, ok ? "SAVED TO THE CARD" : "COULD NOT SAVE", BRIGHT);
            if (!ok) line(2, "IS THE CARD IN?", DIM);
            uvm2_frame_end();
        }
#ifdef UVM2_PITREX
        /* Started from a menu: back to it. When that does not happen the reason goes on the
         * screen — a way back that fails in silence looks like a program that never tried —
         * and the calibration screen comes round again. */
        uvm2_pitrex_to_menu();
        if (uvm2_pitrex_to_menu_refused != UVM2_TO_MENU_NO_MENU) {
            char why[LINE_CHARS + 1];
            snprintf(why, sizeof why, "NO WAY BACK: %d", uvm2_pitrex_to_menu_refused);
            for (int i = 0; i < RESULT_FRAMES; i++) {
                uvm2_frame_begin();
                uvm2_draw_intensity(BRIGHT);
                line(1, why, BRIGHT);
                uvm2_frame_end();
            }
        }
#endif
    }
}
