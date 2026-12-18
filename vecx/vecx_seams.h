/* vecx_seams.h — the two places where the emulator core hands something to the console,
 * as macros: the plain thing, unless a test build takes it out (the Makefile's variants). */
#ifndef VECX_SEAMS_H
#define VECX_SEAMS_H

#define VECX_TEST_BRIGHT      0x5F     /* VECX_TEST_FLAT: every line at this */

#ifdef VECX_TEST_FLAT
#define VECX_COLOR(c) VECX_TEST_BRIGHT
#else
#define VECX_COLOR(c) (c)
#endif

#ifdef VECX_TEST_MUTE
#define VECX_PSG(reg, value) ((void)0)
#else
#define VECX_PSG(reg, value) v_writePSG(reg, value)
#endif

/* The emulated VIA's writes that his source also sends to the console's own VIA (the
 * Makefile says why they go nowhere here). */
#define VECX_VIA_SET(address, value) ((void)0)

/* Print_Str: the emulated BIOS draws its strings itself (the console's own characters, as
 * the beam really traces them), or, with VECX_TEXT_BY_LIBRARY, the string is handed to the
 * library as his source does. */
#ifdef VECX_TEXT_BY_LIBRARY
#define VECX_PRINTSTR(cycles) cycles = PrintStr(cycles)
#else
#define VECX_PRINTSTR(cycles) ((void)0)
#endif

/* THE STICKS, each frame (main.c's readevents, gen_main.sh): both of them, with the value the
 * SDK read (centred on the stick's rest, -128..127), as the emulated joystick pots. The
 * emulated comparator holds a pot as an unsigned DAC value, the signed one with its top bit
 * flipped (edac.c: xsh = data ^ 0x80), so a reading goes in the same way. The SDK reads stick
 * 2 only when asked (uvm2_input_set_two_sticks); asking every frame costs nothing. */
#include <stdint.h>
extern int8_t currentJoy1X, currentJoy1Y, currentJoy2X, currentJoy2Y;
extern void uvm2_input_set_two_sticks(int enable);
extern void v_readJoystick2Analog(void);
#define VECX_POT(v) ((uint8_t)((uint8_t)(int8_t)(v) ^ 0x80u))
#define VECX_STICKS() do {                                  \
        uvm2_input_set_two_sticks(1);                       \
        v_readJoystick2Analog();                            \
        vecx_input(VECTREX_PAD1_X, VECX_POT(currentJoy1X)); \
        vecx_input(VECTREX_PAD1_Y, VECX_POT(currentJoy1Y)); \
        vecx_input(VECTREX_PAD2_X, VECX_POT(currentJoy2X)); \
        vecx_input(VECTREX_PAD2_Y, VECX_POT(currentJoy2Y)); \
    } while (0)

/* THE BIOS'S DASHED LINES (Draw_Pat_VL: the two boxes of the intro, with a pattern that moves
 * every few frames). His source hands each line to his library with the pattern byte, and his
 * library sends that byte to the console's shift register, which blanks the beam on its
 * zeros. The SDK draws lines, not shift-register patterns, so the dashes are cut here, from
 * the time the emulated beam takes: the line lasts `cycles` (T1's latch, the scale), the VIA
 * shifts one bit out every VECX_PAT_BIT_CYCLES (ACR mode 110) and keeps the last one, and the
 * BIOS writes the byte again every VECX_PAT_LOOP_CYCLES (LF459: LDA ext 5, STA 4, NOP 2,
 * BITB 4, BEQ 3), having written it VECX_PAT_LEAD cycles before the ramp opens (STA SR, then
 * CLR T1H). Without this the boxes came out solid (2026-11-29). */
#define VECX_PAT_BIT_CYCLES   2
#define VECX_PAT_LOOP_CYCLES 18
#define VECX_PAT_LEAD         6
extern void v_directDraw32(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t brightness);
static inline int vecx_pat_lit(uint8_t pattern, unsigned c)
{
    unsigned bit = ((c + VECX_PAT_LEAD) % VECX_PAT_LOOP_CYCLES) / VECX_PAT_BIT_CYCLES;
    if (bit > 7) bit = 7;                                  /* the last bit stays out */
    return (pattern >> (7 - bit)) & 1;
}
static inline void vecx_draw_patterned(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                                       uint8_t brightness, uint8_t pattern, unsigned cycles)
{
    if (!pattern || !cycles) return;
    for (unsigned c = 0; c < cycles; ) {
        if (!vecx_pat_lit(pattern, c)) { c++; continue; }
        unsigned e = c;
        while (e < cycles && vecx_pat_lit(pattern, e)) e++;
        v_directDraw32(x0 + (int32_t)((int64_t)(x1 - x0) * c / cycles), y0 + (int32_t)((int64_t)(y1 - y0) * c / cycles),
                       x0 + (int32_t)((int64_t)(x1 - x0) * e / cycles), y0 + (int32_t)((int64_t)(y1 - y0) * e / cycles),
                       brightness);
        c = e;
    }
}
#define VECX_PATTERNED(x0, y0, x1, y1, b, pattern, scale) vecx_draw_patterned(x0, y0, x1, y1, b, pattern, scale)

/* THE BEAM ON THE TUBE, BEHIND THE INTEGRATORS (gen_edac.py says why and where the number
 * comes from). The analog step's inputs for this cycle go in, the ones of VECX_BEAM_LAG cycles
 * ago come out. */
#ifndef VECX_BEAM_LAG
#define VECX_BEAM_LAG 9
#endif
#define VECX_BEAM_LAG_RING 16            /* a power of two above the lag */
static inline void VECX_BEAM_LAG_STEP(uint8_t *ramp, int32_t *dx, int32_t *dy, int *zero)
{
    static uint8_t  s_ramp[VECX_BEAM_LAG_RING];
    static int32_t  s_dx[VECX_BEAM_LAG_RING], s_dy[VECX_BEAM_LAG_RING];
    static uint8_t  s_zero[VECX_BEAM_LAG_RING] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    static unsigned s_at;
    const unsigned in = s_at & (VECX_BEAM_LAG_RING - 1u);
    const unsigned out = (s_at - VECX_BEAM_LAG) & (VECX_BEAM_LAG_RING - 1u);
    s_ramp[in] = *ramp; s_dx[in] = *dx; s_dy[in] = *dy; s_zero[in] = (uint8_t)*zero;
    *ramp = s_ramp[out]; *dx = s_dx[out]; *dy = s_dy[out]; *zero = s_zero[out];
    s_at++;
}

/* A LINE OF NO LENGTH ON THE END OF ITS NEIGHBOUR is the beam standing lit on a corner, not a
 * dot the program drew: left out (gen_main.sh says why). `v` indexes main.c's vectors[]. */
#define VECX_IS_CORNER_DWELL(v)                                                           \
    (vectors[v].x0 == vectors[v].x1 && vectors[v].y0 == vectors[v].y1 &&                \
     (((v) > 0 && vectors[(v) - 1].x1 == vectors[v].x0 && vectors[(v) - 1].y1 == vectors[v].y0) || \
      ((v) + 1 < vector_draw_cnt && vectors[(v) + 1].x0 == vectors[v].x0 && vectors[(v) + 1].y0 == vectors[v].y0)))
#define VECX_LINE(v, x0, y0, x1, y1, c) \
    do { if (!VECX_IS_CORNER_DWELL(v)) v_directDraw32(x0, y0, x1, y1, c); } while (0)

/* Where its settings file is (the Makefile: it starts in roms/, and the file is not a rom). */
#define VECX_INI "/gamedata/vecx/vectrex.ini"

#endif
