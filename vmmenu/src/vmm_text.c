/* vmm_text.c — VMMenu's PrintString, with the strokes of each character worked out once.
 *
 * THE SAME LETTERS (VMMenu's own, vchars.c), worked out cheaper. On the first Zero one core works the
 * picture out and draws it, and both have to fit in 20 ms: with the lists of eight names the menu
 * was at 40 to 47 pictures a second (measured 2026-12-19), and what was left to take from was
 * text. Upstream's took eight sines and cosines for every stroke, drew the strokes as the table
 * lists them, with the beam off between one and the next, and went back to the left for every line.
 *
 * Here: the rotation is worked out once a string; each character's strokes are ordered, once, so
 * that they follow on from one another as far as they can, with those in line joined into one; and
 * a line starts from the end that is nearer to where the last one finished. THE BEAM GAINS NOTHING
 * from the order (14.5 ms for nine names before, 14.9 after: each stroke has a fixed price, however
 * long): what is saved is the working out.
 */
#include <math.h>
#include <string.h>
#include <ctype.h>
#include "vmmstddef.h"
#include "VMM-SDL.h"
#include "vchars.h"

#define DEG            ((float)(M_PI / 180.0))
#define GLYPH_WIDTH    2        /* the characters' box in vchars.c */
#define GLYPH_HEIGHT   4
#define GLYPH_SPACE    1
#define GLYPH_STROKES  16
#define GLYPHS         128

typedef struct { signed char x0, y0, x1, y1; } stroke;
typedef struct { signed char ready, n; stroke s[GLYPH_STROKES]; } glyph;
static glyph s_glyph[GLYPHS];
static float s_pen_x, s_pen_y;          /* where the last string of this picture ended */

/* A picture starts: the pen at the far left, so that EVERY PICTURE WRITES THE SAME WAY ROUND.
 * Kept from the picture before, a line alone on the screen (the screensaver's "PRESS ANY CONTROL
 * FOR MENU") was written from the left in one and from the right in the next, and the beam, which
 * is off by a little at the end of what it draws, showed it twice (2026-12-19). */
void vmm_text_picture(void)
{
    s_pen_x = (float)X_MIN;
    s_pen_y = 0.f;
}

/* How many names of a list show at once (gen_vmmenu.sh puts it where VMMenu had 8). A name of
 * ten letters is some 2 ms of the first Zero's 20, worked out and drawn. Atari, the
 * fullest group, gave 46 pictures a second with six names and 50 with five (2026-12-19); ten
 * flickered a little on the console, and eight was asked for (2026-12-22). */
volatile int vmm_list_rows = 8;

extern int optz[];

static int apart(int x0, int y0, int x1, int y1) { return (x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0); }

/* Starting with stroke `first` (backwards if `flip`), always the nearest next. Returns the length
 * jumped, with the jump into the character (from its left) and out of it (to its right). */
static float ordered(const stroke *in, int n, int first, int flip, stroke *out)
{
    unsigned used = 0;
    float jumped = 0.f;
    int at = first, back = flip, x = 0, y = GLYPH_HEIGHT / 2;
    for (int k = 0; k < n; k++) {
        if (k) {
            int best = -1;
            for (int i = 0; i < n; i++) {
                if (used >> i & 1u) continue;
                const int a = apart(x, y, in[i].x0, in[i].y0), b = apart(x, y, in[i].x1, in[i].y1);
                if (best < 0 || a < best) { best = a; at = i; back = 0; }
                if (b < best) { best = b; at = i; back = 1; }
            }
        }
        used |= 1u << at;
        const stroke s = in[at];
        out[k] = back ? (stroke){ s.x1, s.y1, s.x0, s.y0 } : s;
        jumped += sqrtf((float)apart(x, y, out[k].x0, out[k].y0));
        x = out[k].x1;
        y = out[k].y1;
    }
    return jumped + sqrtf((float)apart(x, y, GLYPH_WIDTH, GLYPH_HEIGHT / 2));
}

static const glyph *glyph_of(char c)
{
    glyph *g = &s_glyph[(unsigned char)c % GLYPHS];
    if (g->ready) return g;
    g->ready = 1;
    const vShape v = fnGetChar(c);
    stroke in[GLYPH_STROKES], out[GLYPH_STROKES];
    int n = 0;
    for (int i = 0; i + 3 < v.size && n < GLYPH_STROKES; i += 4)
        in[n++] = (stroke){ (signed char)v.array[i], (signed char)v.array[i + 1], (signed char)v.array[i + 2], (signed char)v.array[i + 3] };
    float best = -1.f;
    for (int first = 0; first < n; first++)
        for (int flip = 0; flip < 2; flip++) {
            const float j = ordered(in, n, first, flip, out);
            if (best >= 0.f && j >= best) continue;
            best = j;
            memcpy(g->s, out, sizeof out);
        }
    /* strokes in line, one after the other, are one */
    for (int i = 0; i < n; i++) {
        const stroke s = g->s[i];
        stroke *p = g->n ? &g->s[g->n - 1] : 0;
        if (p && p->x1 == s.x0 && p->y1 == s.y0) {
            const int ax = p->x1 - p->x0, ay = p->y1 - p->y0, bx = s.x1 - s.x0, by = s.y1 - s.y0;
            if (ax * by == ay * bx && ax * bx + ay * by > 0) { p->x1 = s.x1; p->y1 = s.y1; continue; }
        }
        g->s[g->n++] = s;
    }
    return g;
}

/* Centred on xpos, ypos: the characters turned by `charangle`, the line by `lineangle`. */
void PrintString(char *text, int xpos, int ypos, int charangle, float xScale, float yScale, int lineangle)
{
    const int length = (int)strlen(text);
    if (!length) return;
    const float step = (float)(GLYPH_WIDTH + GLYPH_SPACE) * xScale;
    const float dx = step * cosf((float)lineangle * DEG), dy = step * sinf((float)lineangle * DEG);
    const float cs = cosf((float)charangle * DEG), sn = sinf((float)charangle * DEG);
    const float half = (float)(length - 1) / 2.f;
    const float ax = (float)xpos - half * dx, ay = (float)ypos - half * dy;
    const float bx = (float)xpos + half * dx, by = (float)ypos + half * dy;
    const int back = hypotf(bx - s_pen_x, by - s_pen_y) < hypotf(ax - s_pen_x, ay - s_pen_y);
    for (int k = 0; k < length; k++) {
        const int i = back ? length - 1 - k : k;
        const char c = optz[o_ucase] ? (char)toupper((unsigned char)text[i]) : text[i];
        const glyph *g = glyph_of(c);
        const float ox = ax + (float)i * dx, oy = ay + (float)i * dy;
        for (int j = 0; j < g->n; j++) {
            stroke s = g->s[back ? g->n - 1 - j : j];
            if (back) s = (stroke){ s.x1, s.y1, s.x0, s.y0 };
            const float x0 = (float)(s.x0 - GLYPH_WIDTH / 2) * xScale, y0 = (float)(s.y0 - GLYPH_HEIGHT / 2) * yScale;
            const float x1 = (float)(s.x1 - GLYPH_WIDTH / 2) * xScale, y1 = (float)(s.y1 - GLYPH_HEIGHT / 2) * yScale;
            drawvector((point){ x0 * cs - y0 * sn, x0 * sn + y0 * cs }, (point){ x1 * cs - y1 * sn, x1 * sn + y1 * cs }, ox, oy);
        }
    }
    s_pen_x = back ? ax : bx;
    s_pen_y = back ? ay : by;
}
