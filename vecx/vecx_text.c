/* vecx_text.c -- the BIOS's text drawn the way the BIOS draws it: a row of a string is ONE sweep.
 *
 * Print_Str opens the ramp, and every 18 cycles writes a character's row of 8 dots to the VIA's
 * shift register, which puts a dot out every 2 cycles. The emulated beam turns that into a line per
 * run of lit dots, 375 of them in the BIOS's own title, and the SDK drew each as a stroke of its
 * own: a jump and a ramp for a stroke of a unit and a half. The dots trembled, each with its own
 * jump's error, and were burnt, since a ramp has a shortest length (2026-12-18).
 *
 * Here the runs of a row are put together again into the bytes they came from and go out with
 * uvm2_draw_sweep_sr_speed: one ramp, the shift register, the same dots. A row is recognised by the beam's
 * speed, kept for each line (VECX_COLOR, vecx_seams.h): its runs start and end on whole dots of 2
 * cycles, none is longer than a byte, and cells of 18 cycles hold them all. Anything else is drawn
 * as the lines it is. */
#include <stdint.h>
#include "vecx.h"
#include "edac.h"

enum { DOT = 2, STEP = 18, SLOTS = STEP / DOT, BITS = 8,  /* cycles, cycles, dots; a byte */
       CELLS_MAX = 62,                                   /* vx_draw_line_sr_seq's 64, less the first and the last */
       SPEED_MAX = 126,                                  /* uvm2_draw_sweep_sr's */
       ROWS_MAX = 4096 };

extern void uvm2_draw_intensity(int b);
extern void uvm2_draw_move_abs_q4(int x_q4, int y_q4);
extern void uvm2_draw_jump_exact(int on);
extern int  uvm2_draw_sweep_sr_speed(int speed, const unsigned char *pattern, int n, int step);
/* the emulator's units (DAC value times cycles) in 1/16 of the SDK's, to the nearest */
static int q4(int32_t v)
{
    const int32_t s = (int32_t)DRAW_SCALE;
    return (int)((v * 16 + (v < 0 ? -s : s) / 2) / s);
}

int16_t vecx_speed[VECX_SPEEDS];             /* units a cycle in X, for each of vectors[] */

static struct row { uint32_t first; uint16_t runs, text; } s_row[ROWS_MAX];
static uint32_t s_rows, s_next;              /* the row that vecx_text_line is in */

static int is_run(uint32_t v)                /* whole dots on a level line, a byte at most */
{
    if (v >= VECX_SPEEDS || vectors[v].y0 != vectors[v].y1 || vecx_speed[v] <= 0) return 0;
    const int32_t dot = DOT * vecx_speed[v], len = (int32_t)vectors[v].x1 - (int32_t)vectors[v].x0;
    if (len <= 0 || len % dot || len / dot > BITS) return 0;
    return vecx_speed[v] <= SPEED_MAX;       /* drawn at its own speed (VECX_SIZE): more, the ramp cannot */
}
static int follows(uint32_t first, uint32_t v)
{
    if (!is_run(v) || vectors[v].y0 != vectors[first].y0 || vectors[v].color != vectors[first].color || vecx_speed[v] != vecx_speed[first]) return 0;
    const int32_t dot = DOT * vecx_speed[v], gap = (int32_t)vectors[v].x0 - (int32_t)vectors[v - 1].x1;
    return gap > 0 && gap % dot == 0 && (int32_t)vectors[v].x1 - (int32_t)vectors[first].x0 <= (CELLS_MAX - 2) * SLOTS * dot;
}
/* The row's bytes; the number of them (with a blank one at the end, which the sweep gives up) and
 * the dots before the first lit one, or 0 if 18-cycle cells do not hold it. */
static int bytes_of(const struct row *r, uint8_t *out, int *before)
{
    const int32_t dot = DOT * vecx_speed[r->first], x0 = (int32_t)vectors[r->first].x0;
    static uint8_t lit[CELLS_MAX * SLOTS];
    const int dots = ((int32_t)vectors[r->first + r->runs - 1].x1 - x0) / dot;
    for (int phase = 0; phase < SLOTS; phase++) {
        const int cells = (phase + dots + SLOTS - 1) / SLOTS;
        if (cells >= CELLS_MAX) return 0;
        for (int i = 0; i < cells * SLOTS; i++) lit[i] = 0;
        for (uint32_t v = r->first; v < r->first + r->runs; v++)
            for (int i = ((int32_t)vectors[v].x0 - x0) / dot; i < ((int32_t)vectors[v].x1 - x0) / dot; i++) lit[phase + i] = 1;
        int good = 1;
        for (int c = 0; c < cells && good; c++) {
            const uint8_t *cell = lit + c * SLOTS;
            good = cell[BITS] == cell[BITS - 1];          /* after its last bit the register holds it */
            out[c] = 0;
            for (int b = 0; b < BITS; b++) out[c] = (uint8_t)(out[c] << 1 | cell[b]);
        }
        if (good) { out[cells] = 0; *before = phase; return cells + 1; }
    }
    return 0;
}
static void find_rows(void)
{
    s_rows = s_next = 0;
    for (uint32_t v = 0; v < vector_draw_cnt && s_rows < ROWS_MAX; ) {
        uint32_t n = 1;
        if (is_run(v)) while (v + n < vector_draw_cnt && follows(v, v + n)) n++;
        s_row[s_rows++] = (struct row){ v, (uint16_t)n, (uint16_t)(n > 1) };
        v += n;
    }
    /* A row with a single run (the top of a 7) could be any short stroke: it is text next to text. */
    for (uint32_t i = 1; i < s_rows; i++)
        if (!s_row[i].text && s_row[i - 1].text && is_run(s_row[i].first) && vecx_speed[s_row[i].first] == vecx_speed[s_row[i - 1].first]) s_row[i].text = 1;
    for (uint32_t i = s_rows; i-- > 1; )
        if (!s_row[i - 1].text && s_row[i].text && is_run(s_row[i - 1].first) && vecx_speed[s_row[i - 1].first] == vecx_speed[s_row[i].first]) s_row[i - 1].text = 1;
}
static int sweep(const struct row *r)
{
    uint8_t bytes[CELLS_MAX + 1];
    int before, n = bytes_of(r, bytes, &before);
    if (!n) return 0;
    const int32_t cell = SLOTS * DOT * vecx_speed[r->first], y = -((int32_t)vectors[r->first].y0 - DAC_MAX_Y / 2);
    int32_t x = (int32_t)vectors[r->first].x0 - DAC_MAX_X / 2 - before * DOT * vecx_speed[r->first];
    /* A BLANK CELL FIRST, as Print_Str has the ramp open a character's time before its first one:
     * lit from the ramp's start, the first letter was squeezed, the beam not yet at its speed. */
    for (int at = 0; at < n - 1; ) {                      /* as many as fit in one, and go on */
        uint8_t out[CELLS_MAX + 2] = { 0 };
        for (int i = at; i < n; i++) out[1 + i - at] = bytes[i];
        /* at the cartridge's own speed: rounded from each row's length, the rows of a long line
         * ran at different ones and its last letters came apart (2026-12-18) */
        if (!vectors[r->first].color) return 1;
        uvm2_draw_intensity(vectors[r->first].color);
        /* EVERY ROW WHERE IT BELONGS. A jump is a whole speed for a time, and at this length it lands
         * on multiples of half a row's height: rows 136 units apart came out at 131, 131, 196, a gap
         * across the middle of the letters (Aklabeth, 2026-12-18). */
        uvm2_draw_jump_exact(1);
        uvm2_draw_move_abs_q4(q4(x - cell), q4(y));
        uvm2_draw_jump_exact(0);
        const int done = uvm2_draw_sweep_sr_speed(vecx_speed[r->first], out, 1 + n - at, STEP) - 1;
        if (done <= 0) return at > 0;
        at += done;
        x += done * cell;
    }
    return 1;
}
/* For each line of the picture in order: 1 if it has been drawn, with its row. */
int vecx_text_line(uint32_t v)
{
    static uint32_t s_until;
    if (v == 0) { find_rows(); s_until = 0; }
    if (v < s_until) return 1;
    while (s_next < s_rows && s_row[s_next].first < v) s_next++;
    if (s_next >= s_rows || s_row[s_next].first != v || !s_row[s_next].text || !sweep(&s_row[s_next])) return 0;
    s_until = v + s_row[s_next].runs;
    return 1;
}
