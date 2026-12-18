/* frame_test — one frame of the Vectrex emulator's output, drawn for ever.
 *
 * The emulator of ports/vecx draws Web Wars wrong on the console; on the host the list of
 * lines its core hands over is right (../host), the board's own list is the same one, number
 * for number (vecx_dump.c), and this program — that list, one frame of it, fixed, drawn the
 * way the emulator's render() does — is perfect on the tube (2026-11-24). So what breaks the
 * picture is something the running emulator does besides drawing its lines, and the builds of
 * this program add those things back one at a time (the Makefile's variants):
 *
 *   FRAME_TEXT   the frame's strings, drawn after the lines as the emulator draws them
 *   FRAME_PSG    the sound chip's registers written after the lines
 *   FRAME_BUSY   the time the emulator spends emulating between the lines and the next frame
 */
#include <vectrex/vectrexInterface.h>

static const struct { int x0, y0, x1, y1, bright; } LINES[] = {
#include "frame_lines.i"
};
#define LINE_COUNT (int)(sizeof LINES / sizeof LINES[0])

/* frame 1300's strings (host/bench, its T lines), with the BIOS's default text size */
#define TEXT_WIDTH     72
#define TEXT_HEIGHT    (-8)
#define TEXT_END       0x80
#define PSG_REGISTERS  14
#define PSG_TEST_VALUE 0          /* silence: the writes are what is tested, not the sound */
#define BUSY_US        10000u     /* "game core us 10396" in the emulator's report */

int main(void)
{
    static char score[] = "***\x80", speed[] = "   158\x80";
    vectrexinit(1);
    v_init();
    for (;;) {
        v_readButtons();
        v_readJoystick1Analog();
        v_WaitRecal();
        for (int i = 0; i < LINE_COUNT; i++)
            v_directDraw32(LINES[i].x0, LINES[i].y0, LINES[i].x1, LINES[i].y1, (uint8_t)LINES[i].bright);
#ifdef FRAME_PSG
        for (int r = 0; r < PSG_REGISTERS; r++) v_writePSG((uint8_t)r, PSG_TEST_VALUE);
#endif
#ifdef FRAME_TEXT
        v_printStringRaster(-32, 118, score, TEXT_WIDTH, TEXT_HEIGHT, TEXT_END);
        v_printStringRaster(61, 118, speed, TEXT_WIDTH, TEXT_HEIGHT, TEXT_END);
#endif
#ifdef FRAME_BUSY
        for (uint32_t t0 = v_micros(); (uint32_t)(v_micros() - t0) < BUSY_US; ) { }
#endif
    }
}
