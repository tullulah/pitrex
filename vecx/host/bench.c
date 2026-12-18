/* bench.c — the Vectrex emulator of ports/vecx on the host: the same core, the same
 * configuration (no DIRECT_EMULATION), no console. It runs a cartridge for a number of
 * frames and writes the lines of the chosen ones, in the core's own coordinates, for
 * lines_to_png.py. What it answers: is a wrong picture on the tube wrong already in the list
 * of lines the core hands over, or only after we draw it?
 *
 *   ./bench CART.BIN frames first_dump_frame dump_count > lines.txt
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "vecx.h"
#include "e6809.h"
#include "e6522.h"
#include "e8910.h"
#include "edac.h"

void vectrexwrite(int a, int v) { (void)a; (void)v; }
int  vectrexread(int a) { (void)a; return 0; }
void v_writePSG(uint8_t r, uint8_t v) { (void)r; (void)v; }
/* The controller is read through the sound chip's port (register 14, buttons active low).
 * Button 4 is pressed for PRESS_FRAMES every PRESS_EVERY frames once the title is up, which
 * is what gets a cartridge from its title into the game. */
#define PSG_PORT      14
#define PRESS_FROM    900
#define PRESS_EVERY   100
#define PRESS_FRAMES  10
#define BUTTON_4      0x08
static int s_frame;
uint8_t v_readPSG(uint8_t r)
{
    if (r != PSG_PORT) return 0xFF;
    const int pressed = s_frame >= PRESS_FROM && (s_frame - PRESS_FROM) % PRESS_EVERY < PRESS_FRAMES;
    /* (BENCH_BUTTONS in the environment: others, a bit each) */
    return pressed ? (uint8_t)~(getenv("BENCH_BUTTONS") ? atoi(getenv("BENCH_BUTTONS")) : BUTTON_4) : 0xFF;
}
void v_setBrightness(uint8_t b) { (void)b; }
void v_resetIntegratorOffsets0(void) { }
void v_moveToImmediate8(int8_t x, int8_t y) { (void)x; (void)y; }
void v_setScaleForced(uint16_t s) { (void)s; }
uint8_t v_readButtons(void) { return 0; }
uint8_t v_directReadButtons(void) { return 0; }
void v_readJoystick1Analog(void) { }
void v_readJoystick1Digital(void) { }
int cycleEquivalent, swapPorts, usePipeline, bufferType;
int8_t currentJoy1X, currentJoy1Y, currentJoy2X, currentJoy2Y;
uint8_t currentButtonState;
char bootUpName[128];
int isForcedinternalStringDisplay, isTerminalAccessAllowed;

static int s_first, s_count, s_total_lines;

#define BANK_BYTES  32768u
#define STICK_CENTRE 0x80
#define TEXT_CYCLES 1000          /* what a string costs the emulated program: a placeholder */
int v_printStringRaster(int8_t x, int8_t y, char *s, int8_t xs, int8_t ys, unsigned char delim)
{
    (void)xs; (void)ys; (void)delim;
    if (s_frame >= s_first && s_frame < s_first + s_count) printf("T %d %d %d %.20s\n", s_frame, x, y, s);
    return TEXT_CYCLES;
}
/* the dashes of the BIOS's patterned lines, as vecx_seams.h cuts them */
void v_directDraw32(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t b)
{
    if (s_frame >= s_first && s_frame < s_first + s_count)
        printf("P %d %d %d %d %d %d\n", s_frame, x0, y0, x1, y1, b);
}
/* The text's sweeps (vecx_text.c), put back into the lines they stand for: BENCH_SWEEP=1 draws the
 * picture as the board does, and its L lines must be the ones without it. The register holds its
 * last bit from the 8th dot to the next byte. The last byte is given up, as uvm2_draw_sweep_sr
 * does, and BENCH_FITS caps the bytes of a sweep. */
volatile uint32_t DRAW_SCALE = 16;                /* 1/16 of a unit is then one of the emulator's */
static int s_sweeps;
static int s_at_x, s_at_y, s_at_b;
void uvm2_draw_intensity(int b) { s_at_b = b; }
void uvm2_draw_jump_exact(int on) { (void)on; }
void uvm2_draw_move_abs_q4(int x, int y) { s_at_x = x; s_at_y = y; }
int uvm2_draw_sweep_sr_speed(int speed, const unsigned char *pattern, int n, int step)
{
    const int x0 = s_at_x, y0 = s_at_y, y1 = s_at_y, b = s_at_b;
    const int cap = getenv("BENCH_FITS") ? atoi(getenv("BENCH_FITS")) : n, fits = n < cap ? n : cap, drawn = fits > 1 ? fits - 1 : fits;
    const int slots = step / 2, dots = drawn * slots, dot = 2 * speed;
    s_sweeps++;
    for (int i = 0; i < dots; ) {
        #define LIT(k) ((k) < dots && (pattern[(k) / slots] >> ((k) % slots > 7 ? 0 : 7 - (k) % slots) & 1))
        if (!LIT(i)) { i++; continue; }
        int e = i;
        while (LIT(e)) e++;
        printf("L %d %d %d %d %d %d\n", s_frame, x0 + i * dot, y0, x0 + e * dot, y1, b);
        i = e;
    }
    return drawn;
}
/* main.c's render(), with the drawing replaced by a line of text */
static void render(void)
{
    if (s_frame >= s_first && s_frame < s_first + s_count)
        for (size_t v = 0; v < vector_draw_cnt; v++)
            if (!getenv("BENCH_SWEEP") || !vecx_text_line(v)) printf("L %d %d %d %d %d %d\n", s_frame,
                   (int)vectors[v].x0 - DAC_MAX_X / 2, -((int)vectors[v].y0 - DAC_MAX_Y / 2),
                   (int)vectors[v].x1 - DAC_MAX_X / 2, -((int)vectors[v].y1 - DAC_MAX_Y / 2),
                   vectors[v].color);
    s_total_lines += (int)vector_draw_cnt;
    {
        extern int currentBank;
        fprintf(stderr, "frame %d: %d lines", s_frame, (int)vector_draw_cnt);
        if (getenv("BENCH_PC")) fprintf(stderr, "  pc %04x bank %d", CPU.reg_pc, currentBank);
        fprintf(stderr, "\n");
    }
    s_frame++;
}

int main(int argc, char **argv)
{
    if (argc < 5) { fprintf(stderr, "bench CART frames first count\n"); return 2; }
    const int frames = atoi(argv[2]);
    s_first = atoi(argv[3]); s_count = atoi(argv[4]);
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    const size_t n = fread(cart, 1, sizeof cart, f);
    fclose(f);
    fprintf(stderr, "cart: %zu bytes\n", n);
    /* as main.c does it (loadVectrexBin, initRomMemory): one bank size; a cartridge of up to
     * 32 KB repeated in every bank; a 64 KB one (PB6 switching, main.c's 64000..70000) taken
     * as two banks, the pair repeated */
    extern int is64kBankSwitch;
    _used_bank_size = BANKSIZE;
    if (n > 64000 && n < 70000) is64kBankSwitch = 1;
    if (n <= BANK_BYTES)
        for (size_t bank = 1; bank < sizeof cart / BANK_BYTES; bank++) memcpy(cart + bank * BANK_BYTES, cart, BANK_BYTES);
    else if (n < 4 * BANK_BYTES)
        for (size_t pair = 1; pair < 4; pair++) memcpy(cart + pair * 2 * BANK_BYTES, cart, 2 * BANK_BYTES);
    vecx_render = render;
    vecx_reset();
    /* the stick at rest, as main.c's readevents gives it with nobody touching it */
    /* (BENCH_STICK_X / BENCH_STICK_Y in the environment hold it somewhere else: 0..255) */
    vecx_input(VECTREX_PAD1_X, getenv("BENCH_STICK_X") ? (uint8_t)atoi(getenv("BENCH_STICK_X")) : STICK_CENTRE);
    vecx_input(VECTREX_PAD1_Y, getenv("BENCH_STICK_Y") ? (uint8_t)atoi(getenv("BENCH_STICK_Y")) : STICK_CENTRE);
    vecx_input(VECTREX_PAD2_X, STICK_CENTRE); vecx_input(VECTREX_PAD2_Y, STICK_CENTRE);
    e8910_init();
    while (s_frame < frames) vecx_emulate(VECTREX_MHZ / 50);
    fprintf(stderr, "%d frames, %d lines\n", s_frame, s_total_lines);
    return 0;
}

/* the rest of what the core links against: the console's pins and the library's debug */
int __bcm2835_gpio_lev(int pin) { (void)pin; return 0; }
int ioDone, isVecMania, vectrexButtonState;
void vDebugTo(void) { }
int v_printStringRasterFont() { return TEXT_CYCLES; }
void v_readJoystick1Analog1() { }
void v_readJoystick1Digital1() { }
