/* vi_on_sdk.c — the names the baremetal tree's programs call in Malban's drawing library
 * (vectrexInterface), provided on the uvmc2-sdk: his menu first, then his emulators.
 *
 * Those programs are written against his drawing library. The declarations still
 * come from his headers, so every signature here is checked against them; the bodies are
 * ours. The drawing calls the ports already share with that library — v_directDraw32,
 * v_WaitRecal, the buttons and the stick — are the SDK bridge's (rp2350-sdk/sdk_rp2350.c);
 * this file is the rest:
 *
 *   text         his font's sizes and baseline, drawn with the SDK's font at the same width
 *   clipping     the two windows the start-up animation uses
 *   music        the YM player, one frame of registers per picture
 *   the card     chdir/opendir/readdir and ini_parse, over FatFs
 *   start-up     what his library sets up for interrupts and cores: nothing to do here, the
 *                SDK's start-up owns both
 *
 * NOT HERE YET: the start-up sample (pitrexSample.raw). The PiTrex executor does not put
 * sample writes into the list yet, so v_playDirectSampleAll returns at once.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vectrex/vectrexInterface.h>
#include <vectrex/osWrapper.h>
#include <vectrex/mathSupport.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_config.h"

/* THE LINES GO THROUGH HERE FIRST. v_directDraw32 is the bridge's, and the programs call it by
 * that name; the link wraps it (vi_on_sdk.mk: --wrap=v_directDraw32), so their calls arrive at
 * __wrap_v_directDraw32 below — the clipping — and the bridge's own is __real_. */
extern void __real_v_directDraw32(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t b);
extern void uvm2_pitrex_to_menu(void);
extern void v_writePSG(uint8_t reg, uint8_t val);

/* ── State his library owns and the programs read or set directly. ── */
uint8_t usePipeline = 1;
/* HIS PICTURE-SIZE VARIABLES, WHICH SOME OF HIS PROGRAMS SET IN THEIR OWN CODE: every
 * coordinate is multiplied by sizeX / sizeY and moved by offsetX / offsetY (deflection units)
 * on its way out. Word War vi sets 1.4 — it is part of how the program lays its picture out,
 * and without it it is drawn in the middle 70% of that. (The same numbers in a <game>.ini
 * are NOT read: see iniHandler.) */
float   sizeX = 1.0f, sizeY = 1.0f;
int16_t offsetX, offsetY;
unsigned int resetToZeroDifMax;
int16_t currentZSH;                      /* the brightness last set */
int     usbKeyboardAvailable;            /* no USB here: no keyboard */
/* which way his library is reading the stick; here it is always read as a position */
int     irqJoyDigital = 0, irqJoyAnalog = 1;
uint8_t keepDotsTogether;
uint8_t useDoubleTimer;
int     commonHints;
int     clearPipelineIssued;             /* "start the picture over": his pipeline's; every picture is new here */
int     betterRasterPositioning;
/* cycle-counter stamps his emulators leave for his library's frame profile */
uint32_t cpu1Start, cpu1End, cpu2Start, cpu2End, avgStart, avgEnd;
int     clipActive, clipminX, clipminY, clipmaxX, clipmaxY, clipMode;
volatile unsigned int isSMPMode;
volatile unsigned int pendingDisableMultiCore;
double  rotX[4][4], rotY[4][4], rotZ[4][4];        /* mathSupport.h builds them */

/* ── TEXT. His font is drawn on a grid FONT_CELL_W wide and FONT_CELL_H tall, each grid step
 * FONT_BLOW_UP units, times 1.5 per unit of `textSize`, on a field where VI_UNITS_PER_STEP of
 * those are one screen step (-127..127); (x, y) is the left end of the BASELINE. The SDK's
 * font is SDK_GLYPH_APART steps a character and SDK_GLYPH_TALL tall, with (x, y) the TOP
 * left. The menu's layout counts on the WIDTH (it centres titles with strlen * size / 2), so
 * the width is what is kept: the SDK's step is chosen to give his advance. ── */
#define FONT_CELL_W        6
#define FONT_BLOW_UP       15
#define FONT_SCALE_NUM     3          /* SCALEFONT = textSize * 1.5 */
#define FONT_SCALE_DEN     2
#define VI_UNITS_PER_STEP  128        /* startX = x * 128 */
#define SDK_GLYPH_APART    7
#define SDK_GLYPH_TALL     6
#define Q4                 16

/* ── WHERE HIS PICTURE GOES ON THE TUBE. His programs draw in deflection units on a field
 * they take to be the tube; the SDK fits a declared field to the tube this console really
 * has (uvm2_view_field, with WIN X / WIN Y of the calibration). So his field is declared, once
 * (vi_tube_field, from his v_init), as the tube the SDK itself assumes for a console that has
 * not said — the same quantity, measured the same way. Lines get the fit from the bridge;
 * text is placed by this file, so it goes through the same two steps here: his size and
 * offset, then the fit. ── */
#define VI_DEVICE_UNIT 127        /* deflection units in one of the SDK's device units (VS_Q4) */
#define FIT_PROBE      12700      /* a length long enough to read the fit's scale off */
extern void uvm2_view_field(int x0, int x1, int y0, int y1, int aw, int ah);
extern void uvm2_view_map(int32_t *x, int32_t *y);

void vi_tube_field(void)
{
    uvm2_view_field(-UVM2_VIEW_REF_WIN_X, UVM2_VIEW_REF_WIN_X, -UVM2_VIEW_REF_WIN_Y, UVM2_VIEW_REF_WIN_Y, 0, 0);
}

/* A point of his field -> the SDK's device units, in 1/16. */
static void place_q4(int32_t x, int32_t y, int *x_q4, int *y_q4)
{
    x = (int32_t)(x * sizeX) + offsetX;
    y = (int32_t)(y * sizeY) + offsetY;
    uvm2_view_map(&x, &y);
    *x_q4 = (int)(x * Q4 / VI_DEVICE_UNIT);
    *y_q4 = (int)(y * Q4 / VI_DEVICE_UNIT);
}

/* A length of his (already in 1/16 of a device unit) as long as the picture is drawn. */
static int grow_q4(int len_q4)
{
    int32_t x0 = 0, y0 = 0, x1 = FIT_PROBE, y1 = 0;
    uvm2_view_map(&x0, &y0);
    uvm2_view_map(&x1, &y1);
    return (int)(len_q4 * sizeX * (float)(x1 - x0) / FIT_PROBE);
}

static int text_step_q4(int size)
{
    const int advance_num = size * FONT_CELL_W * FONT_BLOW_UP * FONT_SCALE_NUM * Q4;
    const int advance_den = FONT_SCALE_DEN * VI_UNITS_PER_STEP * SDK_GLYPH_APART;
    return (advance_num + advance_den / 2) / advance_den;
}

void v_printStringMax(int8_t x, int8_t y, char *string, uint8_t textSize, uint8_t brightness, int maxchars)
{
    const int step = grow_q4(text_step_q4(textSize));
    int x_q4, y_q4;
    if (!string || step <= 0 || maxchars <= 0) return;
    place_q4(x * VI_UNITS_PER_STEP, y * VI_UNITS_PER_STEP, &x_q4, &y_q4);
    uvm2_print_text_q4(x_q4, y_q4 + SDK_GLYPH_TALL * step, string, step, brightness, maxchars);
}

void v_printString(int8_t x, int8_t y, char *string, uint8_t textSize, uint8_t brightness)
{
    v_printStringMax(x, y, string, textSize, brightness, (int)strlen(string));
}

/* ── RASTER TEXT (v_printStringRaster): the console's own way of printing — seven sweeps of
 * the beam per line of text, the shift register lighting the dots. His routine sweeps with
 * the DAC at `xSize` for RASTER_CYCLES_PER_CHAR bus cycles a character, so a character is
 * xSize * RASTER_CYCLES_PER_CHAR across in the units of v_directDraw32 (which are DAC value
 * times cycles: VI_FIELD of them from the centre to the edge, as VI_FIELD_STEPS screen
 * steps). Here the same string is drawn with the SDK's stroke font at that advance, its top
 * left where the first sweep would start. The string ends at `delimiter`.
 *
 * It returns what his does: the bus cycles the printing took, which an emulator that calls
 * it adds to its own clock. ── */
#define RASTER_CYCLES_PER_CHAR 18     /* his loop: 15 cycles of wait and the shift register's write */
#define RASTER_SWEEPS          7
#define RASTER_SWEEP_OVERHEAD  60     /* per sweep, around the characters: the fly-back and the set-up */
#define VI_FIELD               (127 * 127)
#define VI_FIELD_STEPS         127
#define RASTER_TEXT_MAX        64

static uint8_t s_brightness = 0x5F;
void v_setBrightness(uint8_t brightness) { s_brightness = brightness; currentZSH = brightness; }

/* (x, y: the text's top left in deflection units) */
static int raster_text(int32_t x, int32_t y, char *string, int8_t xSize, int8_t ySize, unsigned char delimiter)
{
    int x_q4, y_q4;
    char text[RASTER_TEXT_MAX];
    int n = 0;
    (void)ySize;                      /* the stroke font's height follows its width */
    while (n < RASTER_TEXT_MAX - 1 && (unsigned char)string[n] != delimiter && string[n] != 0) {
        text[n] = string[n];
        n++;
    }
    text[n] = 0;
    const int advance_q4 = xSize * RASTER_CYCLES_PER_CHAR * VI_FIELD_STEPS * Q4 / VI_FIELD;
    const int step = grow_q4(advance_q4 / SDK_GLYPH_APART);
    place_q4(x, y, &x_q4, &y_q4);
    if (step > 0 && n > 0) uvm2_print_text_q4(x_q4, y_q4, text, step, s_brightness & 0x7F, n);
    return RASTER_SWEEPS * (n * RASTER_CYCLES_PER_CHAR + RASTER_SWEEP_OVERHEAD);
}

int v_printStringRaster(int8_t x, int8_t y, char *string, int8_t xSize, int8_t ySize, unsigned char delimiter)
{
    return raster_text(x * VI_UNITS_PER_STEP, y * VI_UNITS_PER_STEP, string, xSize, ySize, delimiter);
}

/* ── DRAWING FROM WHERE THE PEN IS: his calls that move and draw by a distance, kept as a
 * position here and sent on as lines between two points. ── */
static int32_t s_pen_x, s_pen_y;
void v_directMove32(int32_t xEnd, int32_t yEnd) { s_pen_x = xEnd; s_pen_y = yEnd; }
void v_directDeltaMove32start(int32_t xLen, int32_t yLen) { s_pen_x += xLen; s_pen_y += yLen; }
void v_directDeltaMoveEnd() { }
void v_directDeltaDraw32(int32_t xLen, int32_t yLen, uint8_t brightness)
{
    v_directDraw32(s_pen_x, s_pen_y, s_pen_x + xLen, s_pen_y + yLen, brightness);
    s_pen_x += xLen; s_pen_y += yLen;
}

/* "Put the beam back at the centre before what comes next" (his pipeline's hint): the SDK's
 * re-zero. */
extern void v_beamNewStroke(void);
void v_addZeroRef() { v_beamNewStroke(); }

/* Raster text in another of his fonts (`rlines` is the font's seven rows of dots): the same
 * stroke font here, whichever was asked for. alternate_raster5 is one such font's table, which
 * programs hand back to this call and never read; alternate_rasterlines is another. */
unsigned char *alternate_raster5[6];
unsigned char *alternate_rasterlines[9];           /* another, as his header declares it */
int v_printStringRasterFont(int8_t x, int8_t y, char *string, int8_t xSize, int8_t ySize,
                            unsigned char delimiter, unsigned char *rlines[])
{
    (void)rlines;
    return v_printStringRaster(x, y, string, xSize, ySize, delimiter);
}

/* The same with the position in the units of v_directDraw32 (his callers pass `x << 7`):
 * VI_UNITS_PER_STEP of them to a screen step. Cutting it down to the eight bits of the call
 * above put every line of GS Basic's text at the same place (2026-11-24). */
int v_printStringRaster16(int x, int y, char *string, int8_t xSize, int8_t ySize, unsigned char delimiter)
{
    return raster_text(x, y, string, xSize, ySize, delimiter);
}

/* A line with a dot pattern: drawn whole. (The pattern is the shift register's, eight dots
 * repeating; the SDK has patterned strokes, and nothing here has needed them yet.) */
void v_directDraw32Patterned(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t brightness, uint8_t pattern)
{
    if (pattern) v_directDraw32(x0, y0, x1, y1, brightness);
}

/* ── CLIPPING, in the units of v_directDraw32.
 *   custom  keep what is inside the window
 *   hard    mode 0 the same; mode 1 the inverse — a hole. A line drawn with
 *           PL_BASE_FORCE_NOT_CLIPPED in commonHints ignores it.
 * The start-up animation is the only user: the big logo with a hole that wanders, and a
 * small logo inside the hole. ── */
static int s_custom_on, s_custom_x0, s_custom_y0, s_custom_x1, s_custom_y1;

static void ordered(int a, int b, int *lo, int *hi) { if (a < b) { *lo = a; *hi = b; } else { *lo = b; *hi = a; } }

void v_setCustomClipping(int enabled, int x0, int y0, int x1, int y1)
{
    s_custom_on = enabled;
    ordered(x0, x1, &s_custom_x0, &s_custom_x1);
    ordered(y0, y1, &s_custom_y0, &s_custom_y1);
}

void v_setHardClipping(int enabled, int mode, int respectOrientation, int x0, int y0, int x1, int y1)
{
    (void)respectOrientation;         /* the SDK turns the whole picture, clipping included */
    clipActive = enabled;
    clipMode   = mode;
    ordered(x0, x1, &clipminX, &clipmaxX);
    ordered(y0, y1, &clipminY, &clipmaxY);
}

/* The stretch of the line (x0,y0)-(x1,y1) inside a window, as the parameters t0 <= t1 along
 * it (Liang-Barsky). Returns 0 if none of it is inside. */
static int inside_span(double x0, double y0, double x1, double y1,
                       double wx0, double wy0, double wx1, double wy1, double *t0, double *t1)
{
    const double p[4] = { -(x1 - x0), x1 - x0, -(y1 - y0), y1 - y0 };
    const double q[4] = { x0 - wx0, wx1 - x0, y0 - wy0, wy1 - y0 };
    double a = 0.0, b = 1.0;
    for (int i = 0; i < 4; i++) {
        if (p[i] == 0.0) { if (q[i] < 0.0) return 0; continue; }
        const double t = q[i] / p[i];
        if (p[i] < 0.0) { if (t > b) return 0; if (t > a) a = t; }
        else            { if (t < a) return 0; if (t < b) b = t; }
    }
    *t0 = a; *t1 = b;
    return 1;
}

static void draw_span(double x0, double y0, double x1, double y1, double a, double b, uint8_t z)
{
    if (b <= a) return;
    __real_v_directDraw32((int32_t)(x0 + (x1 - x0) * a), (int32_t)(y0 + (y1 - y0) * a),
                          (int32_t)(x0 + (x1 - x0) * b), (int32_t)(y0 + (y1 - y0) * b), z);
}

/* A TAP ON EVERY LINE A PROGRAM DRAWS, as it asked for it: nothing, unless a test build of a
 * port defines its own (ports/vecx/vecx_dump.c writes them to the card). */
__attribute__((weak)) void vi_draw_tap(int32_t x0, int32_t y0, int32_t x1, int32_t y1, uint8_t z)
{
    (void)x0; (void)y0; (void)x1; (void)y1; (void)z;
}

void __wrap_v_directDraw32(int32_t ix0, int32_t iy0, int32_t ix1, int32_t iy1, uint8_t z)
{
    double x0 = ix0, y0 = iy0, x1 = ix1, y1 = iy1, a, b;
    vi_draw_tap(ix0, iy0, ix1, iy1, z);
    if (s_custom_on) {
        if (!inside_span(x0, y0, x1, y1, s_custom_x0, s_custom_y0, s_custom_x1, s_custom_y1, &a, &b)) return;
        const double nx0 = x0 + (x1 - x0) * a, ny0 = y0 + (y1 - y0) * a;
        x1 = x0 + (x1 - x0) * b; y1 = y0 + (y1 - y0) * b;
        x0 = nx0; y0 = ny0;
    }
    /* his size and place, after his own window (which is in the coordinates as given) */
    x0 = x0 * sizeX + offsetX; x1 = x1 * sizeX + offsetX;
    y0 = y0 * sizeY + offsetY; y1 = y1 * sizeY + offsetY;
    if (!clipActive || (commonHints & PL_BASE_FORCE_NOT_CLIPPED)) { draw_span(x0, y0, x1, y1, 0.0, 1.0, z); return; }
    const int in = inside_span(x0, y0, x1, y1, clipminX, clipminY, clipmaxX, clipmaxY, &a, &b);
    if (clipMode == 0) {
        if (in) draw_span(x0, y0, x1, y1, a, b, z);
    } else if (!in) {
        draw_span(x0, y0, x1, y1, 0.0, 1.0, z);
    } else {
        draw_span(x0, y0, x1, y1, 0.0, a, z);
        draw_span(x0, y0, x1, y1, b, 1.0, z);
    }
}

/* ── MUSIC. A YM file unpacked by the menu (ymStuff.i) is PSG_REGISTERS bytes per picture.
 * A register is written when its value changes; the envelope shape is written whenever the
 * file gives one, because writing it is what restarts the envelope, and YM_NO_SHAPE in the
 * file means "leave it running". ── */
#define PSG_REGISTERS     14
#define PSG_ENVELOPE      13
#define PSG_MIXER         7
#define PSG_VOLUME_A      8
#define PSG_MIXER_SILENT  0x3F
#define YM_NO_SHAPE       0xFF
#define PSG_NEVER_WRITTEN 0x100

static uint8_t *s_ym;
static int      s_ym_frames, s_ym_pos, s_ym_loop;
static int      s_psg[PSG_REGISTERS];
static int      s_psg_known;

static void psg(int reg, uint8_t val)
{
    if (!s_psg_known) { for (int i = 0; i < PSG_REGISTERS; i++) s_psg[i] = PSG_NEVER_WRITTEN; s_psg_known = 1; }
    if (reg != PSG_ENVELOPE && s_psg[reg] == val) return;
    s_psg[reg] = val;
    v_writePSG((uint8_t)reg, val);
}

void v_initYM(uint8_t *buffer, uint16_t length, int loop)
{
    s_ym = buffer; s_ym_frames = length; s_ym_loop = loop; s_ym_pos = 0;
}

int v_playYM()
{
    if (!s_ym) return 0;
    if (s_ym_pos >= s_ym_frames) {
        if (!s_ym_loop) { s_ym = 0; return 0; }
        s_ym_pos = 0;
    }
    const uint8_t *frame = s_ym + s_ym_pos * PSG_REGISTERS;
    s_ym_pos++;
    for (int i = 0; i < PSG_REGISTERS; i++) {
        if (i == PSG_ENVELOPE && frame[i] == YM_NO_SHAPE) continue;
        psg(i, frame[i]);
    }
    return 1;
}

void v_noSound()
{
    for (int i = 0; i < 3; i++) psg(PSG_VOLUME_A + i, 0);
    psg(PSG_MIXER, PSG_MIXER_SILENT);
}

int v_stopYM() { s_ym = 0; v_noSound(); return 0; }
int v_isYMPlaying() { return s_ym != 0; }
/* The chip's registers through his "double buffer" (written once a picture, only what
 * changed): the same thing the writes here already do. Reading gives back what was written. */
void    v_writePSG_double_buffered(uint8_t reg, uint8_t data) { if (reg < PSG_REGISTERS) psg(reg, data); }
uint8_t v_readPSG_double_buffered(uint8_t reg)
{
    return (reg < PSG_REGISTERS && s_psg_known && s_psg[reg] != PSG_NEVER_WRITTEN) ? (uint8_t)s_psg[reg] : 0;
}
void v_stopSamplePlaying() { }                     /* his digitised samples: not played here yet */
void v_setymPos(int i) { s_ym_pos = i; }
void v_doSound() { }                               /* the writes above are already in the list */

/* ── SOUND EFFECTS (v_playSFXStart, v_playAllSFX): AYFX, the format of Shiru's AY Sound FX
 * Editor, which is what his programs carry their effects in. An effect is a run of frames,
 * one per picture, on ONE channel of the chip:
 *
 *     flags   bits 0-3 volume, bit 4 tone off, bit 5 "a tone period follows",
 *             bit 6 "a noise period follows", bit 7 noise off
 *     [2 bytes: tone period, low first]      if bit 5
 *     [1 byte:  noise period]                if bit 6
 *
 * and ends with the two bytes AYFX_END. v_playAllSFX plays one frame of each running effect;
 * a program calls it once a picture, after the tune's frame (v_playYM), so an effect takes
 * its channel from the tune for as long as it lasts. ── */
#define AYFX_CHANNELS    3
#define AYFX_VOLUME      0x0F
#define AYFX_TONE_OFF    0x10
#define AYFX_HAS_TONE    0x20
#define AYFX_HAS_NOISE   0x40
#define AYFX_NOISE_OFF   0x80
#define AYFX_END_0       0xD0
#define AYFX_END_1       0x20
#define PSG_NOISE        6
#define PSG_MIXER_NOISE_SHIFT 3      /* the mixer's noise bits follow its three tone bits */

static struct { const unsigned char *start, *at; int loop; } s_sfx[AYFX_CHANNELS];

void v_playSFXStart(unsigned char *buffer, int channel, int loop)
{
    if (channel < 0 || channel >= AYFX_CHANNELS) return;
    s_sfx[channel].start = s_sfx[channel].at = buffer;
    s_sfx[channel].loop = loop;
}

void v_playSFXStopForced(int channel)
{
    if (channel < 0 || channel >= AYFX_CHANNELS) return;
    s_sfx[channel].at = 0;
    psg(PSG_VOLUME_A + channel, 0);
}

/* Stop `buffer` if it is what the channel is playing. */
void v_playSFXStop(unsigned char *buffer, int channel)
{
    if (channel >= 0 && channel < AYFX_CHANNELS && s_sfx[channel].start == buffer) v_playSFXStopForced(channel);
}

void v_playAllSFX()
{
    for (int ch = 0; ch < AYFX_CHANNELS; ch++) {
        const unsigned char *p = s_sfx[ch].at;
        if (!p) continue;
        if (p[0] == AYFX_END_0 && p[1] == AYFX_END_1) {
            if (s_sfx[ch].loop) { p = s_sfx[ch].start; }
            else { s_sfx[ch].at = 0; psg(PSG_VOLUME_A + ch, 0); continue; }
        }
        const unsigned char flags = *p++;
        if (flags & AYFX_HAS_TONE)  { psg(2 * ch, p[0]); psg(2 * ch + 1, p[1] & 0x0F); p += 2; }
        if (flags & AYFX_HAS_NOISE) { psg(PSG_NOISE, *p++ & 0x1F); }
        /* this channel's two bits of the mixer (a 1 is "off"), the others as they are */
        int mixer = s_psg_known && s_psg[PSG_MIXER] != PSG_NEVER_WRITTEN ? s_psg[PSG_MIXER] : PSG_MIXER_SILENT;
        mixer &= ~((1 << ch) | (1 << (ch + PSG_MIXER_NOISE_SHIFT)));
        if (flags & AYFX_TONE_OFF)  mixer |= 1 << ch;
        if (flags & AYFX_NOISE_OFF) mixer |= 1 << (ch + PSG_MIXER_NOISE_SHIFT);
        psg(PSG_MIXER, (uint8_t)mixer);
        psg(PSG_VOLUME_A + ch, flags & AYFX_VOLUME);
        s_sfx[ch].at = p;
    }
}
void v_playDirectSampleAll(char *buffer, int size, int rate) { (void)buffer; (void)size; (void)rate; }
void v_playIRQSample(char *buffer, int size, int rate, int mode) { (void)buffer; (void)size; (void)rate; (void)mode; }

/* ── THE BUS IS BROUGHT UP ONCE, BY THE SDK. The baremetal tree's programs begin with
 * vectrexinit(1), the board's own bring-up (libbaremetal): right for a program that owns the
 * bus, and here it would reprogram the board's pins while core 1 is replaying a list on them.
 * The link wraps the name (vi_on_sdk.mk): the first call is the SDK's start-up and goes
 * through; every later one is a program asking again, and gets the same answer. ── */
extern int __real_vectrexinit(char viaconfig);
int __wrap_vectrexinit(char viaconfig)
{
    static int done, result;
    if (!done) { result = __real_vectrexinit(viaconfig); done = 1; }
    return result;
}

/* ── What his library switches on and off around the menu. Here the SDK's start-up owns
 * interrupts, core 1, the buttons and the stick, and they are always on. ── */
void v_setupIRQHandling() { }
void v_removeIRQHandling() { }
void v_setupSMPHandling() { }
void v_removeMultiCore() { }
void v_enableSoundOut(int yesNo) { (void)yesNo; }
/* ── THE CONTROLLER IS READ AT EVERY PICTURE, FOR A PROGRAM THAT SWITCHED IT ON. His library
 * reads the buttons and the stick by itself (from its timer interrupt, or inside v_WaitRecal)
 * once a program has enabled them, and his programs count on it: Elite waits for a button to
 * be let go with `while (currentButtonState) v_WaitRecal();`, which never ends if nothing
 * refreshes that variable (2026-11-24: a black screen after its first message). So the link
 * wraps v_WaitRecal too (vi_on_sdk.mk), and after each picture what was enabled is read. ── */
enum { STICK_OFF, STICK_ANALOGUE, STICK_SWITCH };
static int s_buttons_on, s_stick = STICK_OFF;
extern void v_setAnalog(int on);
extern void __real_v_WaitRecal(void);
void v_readJoystick1Digital();

void v_enableButtons(int yesNo) { s_buttons_on = yesNo; }
void v_enableJoystickDigital(int x1, int y1, int x2, int y2)
{
    (void)x2; (void)y2;
    if (x1 || y1) s_stick = STICK_SWITCH;
    else if (s_stick == STICK_SWITCH) s_stick = STICK_OFF;
}
void v_enableJoystickAnalog(int x1, int y1, int x2, int y2)
{
    (void)x2; (void)y2;
    v_setAnalog(x1 || y1);
    if (x1 || y1) s_stick = STICK_ANALOGUE;
    else if (s_stick == STICK_ANALOGUE) s_stick = STICK_OFF;
}

/* The same kind of tap as vi_draw_tap, on every frame a program closes. */
__attribute__((weak)) void vi_frame_tap(void) { }

void __wrap_v_WaitRecal(void)
{
    vi_frame_tap();
    __real_v_WaitRecal();
    if (s_buttons_on) v_readButtons();
    if (s_stick == STICK_ANALOGUE) v_readJoystick1Analog();
    else if (s_stick == STICK_SWITCH) v_readJoystick1Digital();
}
void v_disableReturnToLoader() { }
void v_setClientHz(int hz) { (void)hz; }
int  v_initKeyboard() { return 0; }
/* THE STICK AS A FOUR-WAY SWITCH: his library's digital read leaves -1, 0 or +1 on each axis,
 * and a program that asks for it compares against exactly those (zBlast: `currentJoy1Y == 1`).
 * Handing it the analogue position instead made the stick do nothing at all there (2026-11-24).
 * Past half its travel counts as pushed.
 *
 * OR, FOR A PROGRAM BUILT WITH VI_STICK_PROPORTIONAL, PUSHED PART OF THE TIME. A game written
 * for a keyboard moves its ship a fixed step for every frame a direction is down, so with a
 * switch the ship has one speed, and on a Vectrex stick that feels wrong (zBlast).
 * The game cannot be told "half speed" — but it can be told the direction is down in half of
 * the frames. The share of frames follows how far the stick is pushed: none inside the dead
 * zone at the centre, all of them from STICK_FULL on, in proportion between the two. The
 * frames are spread evenly (what is owed is carried from read to read), not in bursts. */
#define STICK_PUSHED 64
#ifdef VI_STICK_PROPORTIONAL
#define STICK_DEAD   16       /* of 127: the stick's rest position is not exactly zero */
#define STICK_FULL   110      /* of 127: a stick does not always reach the end of its scale */
#define STICK_ALWAYS 256
static int8_t pushed_axis(int8_t v, int *owed)
{
    const int size = v < 0 ? -v : v;
    if (size <= STICK_DEAD) { *owed = 0; return 0; }
    *owed += size >= STICK_FULL ? STICK_ALWAYS
                                : (size - STICK_DEAD) * STICK_ALWAYS / (STICK_FULL - STICK_DEAD);
    if (*owed < STICK_ALWAYS) return 0;
    *owed -= STICK_ALWAYS;
    return v < 0 ? -1 : 1;
}
void v_readJoystick1Digital()
{
    static int owed_x, owed_y;
    v_readJoystick1Analog();
    currentJoy1X = pushed_axis(currentJoy1X, &owed_x);
    currentJoy1Y = pushed_axis(currentJoy1Y, &owed_y);
}
#else
static int8_t pushed(int8_t v) { return v > STICK_PUSHED ? 1 : v < -STICK_PUSHED ? -1 : 0; }
void v_readJoystick1Digital()
{
    v_readJoystick1Analog();
    currentJoy1X = pushed(currentJoy1X);
    currentJoy1Y = pushed(currentJoy1Y);
}
#endif
/* Core 1 keeps the cache fresh. WITH ONE CORE (the first Zero) it is refreshed only when a frame
 * is drawn, and the programs that wait on this in a loop of its own never got out of it. */
uint8_t v_directReadButtons()
{
#ifndef UVM2_DUAL_CORE
    extern volatile uint8_t uvm2_cached_buttons;
    extern uint8_t uvm2_read_buttons(void);
    uvm2_cached_buttons = uvm2_read_buttons();
#endif
    return v_readButtons();
}

/* The console's sound chip, read: what a program reads there is register 14, the buttons,
 * one bit each and low when pressed. */
#define PSG_BUTTONS 14
uint8_t v_readPSG(uint8_t reg) { return reg == PSG_BUTTONS ? (uint8_t)~v_readButtons() : 0; }

/* The time since start-up, as his library gives it. */
extern uint32_t uvm2_now_us(void);
uint32_t v_micros() { return uvm2_now_us(); }
uint32_t v_millis() { return uvm2_now_us() / 1000u; }

/* A USB keyboard (USPi), for the programs that also take one: there is none. */
int physicalKeyDown[127];
unsigned char USPiKeyboardLastKeyDown() { return 0; }
unsigned char USBKeyboardLastPhysicalKeyDown() { return 0; }
unsigned char USPiKeyboardGetModifiers() { return 0; }
const char *USPiKeyboardPhysicalToKeyboard(unsigned char phys, unsigned char modifiers) { (void)phys; (void)modifiers; return ""; }

/* Back to the menu. */
void returnToPiTrex() { uvm2_pitrex_to_menu(); }
/* his emulators' debugger on the serial port: not here */
void handleUARTInterface() { }

/* SETTINGS in the menu: the SDK's calibration screen. It draws its own frames and saves its
 * own file (config/uvm2.cfg) when left, so there is nothing for v_saveIni to write. */
void v_SettingsGUI(int ownWaitRecal) { (void)ownWaitRecal; uvm2_config_wizard(); }
void v_saveIni() { }

#define BUTTON_4          0x08
#define BUTTONS_PAD_1     0x0F
#define MESSAGE_SIZE      7
#define MESSAGE_BRIGHT    0x5F
#define HINT_SIZE         5
#define HINT_BRIGHT       0x40
void vi_message(char *text)
{
    int released = 0;             /* the button that started the program is still down */
    for (;;) {
        v_WaitRecal();
        v_readButtons();
        v_printString(-120, 20, text, MESSAGE_SIZE, MESSAGE_BRIGHT);
        v_printString(-120, -10, "BUTTON 4 CONTINUES.", HINT_SIZE, HINT_BRIGHT);
        const int down = (currentButtonState & BUTTONS_PAD_1) == BUTTON_4;
        if (!down) released = 1;
        else if (released) return;
    }
}

void v_error(char *message) { for (;;) vi_message(message); }
void v_message(char *message) { vi_message(message); }

#define ERRORI_TEXT_MAX 64
void v_errori(char *message, int i)
{
    char text[ERRORI_TEXT_MAX];
    snprintf(text, sizeof text, "%s %i", message, i);
    v_error(text);
}

/* His library reads its own settings keys through this, and a program's <game>.ini is passed
 * through it first ("was it a general key?"). NOTHING OF THOSE FILES IS USED HERE (since
 * 2026-11-24): neither the console's timing, which is the SDK's calibration, nor the size and
 * place of the picture (SIZE_X, OFFSET_X ...), which are numbers somebody tuned on another
 * console with another library — the picture is fitted to this tube by the SDK's window
 * (WIN X / WIN Y). 0 = not one of mine, and the program, which does not know those keys
 * either, drops them. */
int iniHandler(void *user, const char *section, const char *name, const char *value)
{
    (void)user; (void)section; (void)name; (void)value;
    return 0;
}

/* His programs start with v_init(): the bridge's does nothing on this board; here it is where
 * his picture's field is declared (the link wraps it: vi_on_sdk.mk). */
extern void __real_v_init(void);
void __wrap_v_init(void)
{
    __real_v_init();
    /* VI_PHYSICAL_PICTURE: a program that draws the Vectrex's own picture in the Vectrex's own
     * units — the Vectrex emulator, whose emulated cartridge was written for this tube — is
     * not fitted. The fit scales a field to WIN X / WIN Y of the calibration, so on a console
     * with its tube measured the emulated games came out bigger than on the console itself,
     * the BIOS's frame at the tube's edge and the bottom of a screen of text cut off
     * (2026-11-29; Malban's exact emulator, which draws straight to the VIA, beside it). */
#ifndef VI_PHYSICAL_PICTURE
    vi_tube_field();
#endif
}

/* ── SOUND THAT IS NOT DONE YET. These are his library's players, and until they are written
 * on the SDK a program that uses them is silent where it uses them:
 *   v_addIRQMultiSample  digitised sound mixed and played from his timer interrupt
 * ── */
void v_addIRQMultiSample(char *buf, int size, int mode) { (void)buf; (void)size; (void)mode; }
void initMultiSamples(int rate) { (void)rate; }
void v_enableExtendedSoundOut(int yesNo) { (void)yesNo; }

/* ── THE CARD, with the names his wrapper gives it (osWrapper.h). One directory open at a
 * time is all the menu asks. ── */
static DIR    s_dir;
static dirent s_entry;

/* A FOLDER NAMED FROM THE CARD'S TOP, which on a tidy card is in the program's own folder:
 * GS Basic starts with chdir("/basic"), and its basic/ is games/gsbasic/basic/ (prune_card.py).
 * Without this it stayed at the top, found no autorun.bas, and printed "Ready" for ever
 * (2026-11-24). Tried where it says first; then under the folder the program started in. */
static const char *in_own_folder(const char *path, char *buf, size_t max)
{
#ifdef UVM2_PITREX_GAME_DIR
    FILINFO info;
    const size_t n = sizeof UVM2_PITREX_GAME_DIR - 1u;
    if (path[0] != '/' || f_stat(path, &info) == FR_OK || n + strlen(path) >= max) return path;
    memcpy(buf, UVM2_PITREX_GAME_DIR, n);
    strcpy(buf + n, path);
    return f_stat(buf, &info) == FR_OK ? buf : path;
#else
    (void)buf; (void)max;
    return path;
#endif
}
#define OWN_PATH_MAX 128

int __chdir(char *dir)
{
    char buf[OWN_PATH_MAX];
    return f_chdir(in_own_folder(dir, buf, sizeof buf)) == FR_OK ? 0 : -1;
}
char *__getcwd(char *buf, size_t size)   { return f_getcwd(buf, (UINT)size) == FR_OK ? buf : 0; }
DIR *__opendir(char *name)
{
    char buf[OWN_PATH_MAX];
    return f_opendir(&s_dir, in_own_folder(name, buf, sizeof buf)) == FR_OK ? &s_dir : 0;
}
int   __closedir(DIR *d)                 { f_closedir(d); return 0; }

dirent *__readdir(DIR *d)
{
    FILINFO info;
    if (f_readdir(d, &info) != FR_OK || info.fname[0] == 0) return 0;
    strncpy(s_entry.d_name, info.fname, sizeof s_entry.d_name - 1);
    s_entry.d_name[sizeof s_entry.d_name - 1] = 0;
    s_entry.d_type = (info.fattrib & AM_DIR) ? DT_DIR : DT_REG;
    return &s_entry;
}

/* ── "name = value" text with [sections] and ';' or '#' comments: what the menu asks of
 * ini_parse. The handler returns 0 to stop. Returns 0, or -1 if the file cannot be read. ── */
#define INI_LINE_MAX    256
#define INI_SECTION_MAX 64

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *end = s + strlen(s);
    while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n')) end--;
    *end = 0;
    return s;
}

int ini_parse(const char *filename, ini_handler handler, void *user)
{
    FIL f;
    char section[INI_SECTION_MAX] = "", line[INI_LINE_MAX];
    if (f_open(&f, filename, FA_READ) != FR_OK) return -1;
    while (f_gets(line, sizeof line, &f)) {
        char *s = trim(line);
        if (*s == 0 || *s == ';' || *s == '#') continue;
        if (*s == '[') {
            char *close = strchr(s, ']');
            if (close) { *close = 0; strncpy(section, s + 1, sizeof section - 1); section[sizeof section - 1] = 0; }
            continue;
        }
        char *eq = strchr(s, '=');
        if (!eq) continue;
        *eq = 0;
        if (!handler(user, section, trim(s), trim(eq + 1))) break;
    }
    f_close(&f);
    return 0;
}
