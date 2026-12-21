/* host.c - santa.c on the Mac: the route read from a saved JSON, and frames drawn to SVG
 * instead of the beam, with the beam time each would take by docs/curves.md's model.
 *   make -C test check */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include <stdarg.h>

struct http_request;
#define main santa_main
#include "../src/santa.c"
#undef main

static FILE *svg;
static int curves, dashes;
static double length;
static void poly(const float *x, const float *y, int n)
{
    if (!svg) return;
    fprintf(svg, "<polyline fill='none' stroke='#7f7' stroke-width='0.8' points='");
    for (int i = 0; i < n; i++) fprintf(svg, "%.1f,%.1f ", x[i] + 128, 128 - y[i]);
    fprintf(svg, "'/>\n");
    curves++;
    for (int i = 1; i < n; i++) length += hypot(x[i] - x[i - 1], y[i] - y[i - 1]);
}
/* ── the SDK, as far as santa.c calls it ── */
uint32_t uvm2_now_us(void) { static uint32_t t; return t += 20000; }
volatile uint8_t uvm2_cached_buttons = 0xFF;
volatile uint32_t uvm2_cached_axes;
void uvm2_draw_intensity(int b) { (void)b; }
int uvm2_draw_spline(const float *x, const float *y, int n) { poly(x, y, n); return 1; }
int uvm2_draw_bezier(const float *x, const float *y, int n)
{
    float px[256], py[256]; int m = 0;
    for (int i = 0; i + 3 < n; i += 3)
        for (int k = 0; k <= 8; k++) {
            const float t = k / 8.f, u = 1 - t;
            px[m] = u*u*u*x[i] + 3*u*u*t*x[i+1] + 3*u*t*t*x[i+2] + t*t*t*x[i+3];
            py[m] = u*u*u*y[i] + 3*u*u*t*y[i+1] + 3*u*t*t*y[i+2] + t*t*t*y[i+3];
            m++;
        }
    poly(px, py, m); return 1;
}
static float bzx[1024], bzy[1024]; static int bzn;
void uvm2_bz_begin(void) { bzn = 0; }
void uvm2_bz_fn(void (*f)(void *, float, float *, float *), void *ctx, float t0, float t1, int nseg)
{
    for (int k = 0; k <= nseg * 8; k++) { f(ctx, t0 + (t1 - t0) * k / (nseg * 8), &bzx[bzn], &bzy[bzn]); bzn++; }
}
void uvm2_bz_line(float x, float y) { bzx[bzn] = x; bzy[bzn] = y; bzn++; }
int uvm2_bz_draw(void) { poly(bzx, bzy, bzn); return 1; }
void uvm2_print_text(int x, int y, const char *s, int scale, int b)
{
    (void)b;
    if (svg) fprintf(svg, "<text x='%d' y='%d' font-size='%d' fill='#cfc' font-family='monospace'>%s</text>\n", x + 128, 128 - y, scale * 3, s);
    dashes += (int)strlen(s) * 4;
}
void uvm2_print_text_chained(int x, int y, const char *s, int scale, int b) { uvm2_print_text(x, y, s, scale, b); }
void uvm2_draw_curves_long(void) {}
void uvm2_draw_move_abs(int x, int y) { (void)x; (void)y; }
void uvm2_draw_delta(int dx, int dy) { (void)dx; (void)dy; dashes++; }
int  uvm2_jack_init(void) { return 1; }
int  uvm2_jack_space(void) { return 640; }
void uvm2_jack_write(const int16_t *s, int n) { (void)s; (void)n; }
uint32_t uvm2_list_cycles(void) { return 0; }
void uvm2_frame_end(void) {}
void uvm2_frame_begin(void) {}
static unsigned char card[1 << 20]; static uint32_t card_n;
int uvm2_sd_write(const char *p, const unsigned char *d, uint32_t n) { (void)p; memcpy(card, d, n); card_n = n; return 1; }
uint32_t uvm2_sd_read(const char *p, unsigned char *d, uint32_t max) { (void)p; if (card_n > max) return 0; memcpy(d, card, card_n); return card_n; }
void netlog(const char *fmt, ...) { (void)fmt; }
void netmon_poll(void) {}
int  http_get(const struct http_request *r) { (void)r; return 0; }
void http_close(void) {}
int  http_poll(void) { return 0; }
const char *http_message(void) { return ""; }
int  http_status(void) { return 0; }
int  http_header_copy(const char *n, char *d, int m) { (void)n; (void)d; (void)m; return 0; }
uint32_t http_total(void) { return 0; }
int  http_available(void) { return 0; }
int  http_read(void *d, int m) { (void)d; (void)m; return 0; }
uint32_t http_last_byte_us(void) { return 0; }


static void frame(const char *path, double t)
{
    s_demo = 1; s_demo_t = t;
    for (int i = 0; i < 200; i++) { svg = 0; draw(); }      /* (the view settles) */
    svg = fopen(path, "w");
    fprintf(svg, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 256 256' width='512' height='512'><rect width='256' height='256' fill='#000'/>\n");
    curves = dashes = 0; length = 0;
    draw();
    fprintf(svg, "</svg>\n");
    fclose(svg); svg = 0;
    printf("%s: %d curves, %.0f units, text %d strokes: beam ~%.1f ms\n", path, curves, length, dashes,
           curves * 0.32 + length * 0.0031 + dashes * 0.17 * 0.5);
}

int main(int argc, char **argv)
{
    static char json[4 << 20];
    builtin_route();
    printf("built in: %d stops, %s %d .. %s %d, presents %.0f\n", s_stops, s_stop[1].city, s_stop[1].arr,
           s_stop[s_stops - 2].city, s_stop[s_stops - 2].arr, s_stop[s_stops - 1].presents);
    for (int i = 2; i < s_stops; i++) if (s_stop[i].arr < s_stop[i - 1].dep) printf("OVERLAP at %s\n", s_stop[i].city);
    if (argc > 1) {
        FILE *f = fopen(argv[1], "rb");
        const int n = (int)fread(json, 1, sizeof json, f);
        fclose(f);
        if (!parse_route(json, n)) { printf("PARSE FAILED\n"); return 1; }
        printf("google: %d stops; first %s/%s %.2f,%.2f arr %d; last %s arr %d; presents %.0f\n", s_stops,
               s_stop[1].city, s_stop[1].region, s_stop[1].lat, s_stop[1].lng, s_stop[1].arr,
               s_stop[s_stops - 1].city, s_stop[s_stops - 1].arr, s_stop[s_stops - 1].presents);
        for (int i = 0; i < s_stops; i++) for (const char *c = s_stop[i].city; *c; c++)
            if (*c < 32 || *c > 90) { if (!(*c >= 'a' && *c <= 'z')) printf("odd letter in %s\n", s_stop[i].city); break; }
        save_route();
        const int keep = s_stops; s_stops = 0;
        printf("cache: %s, %d stops again\n", load_route() && s_stops == keep ? "ok" : "BAD", s_stops);
    }
    printf("date: %s\n", parse_http_date("Mon, 21 Dec 2026 19:30:05 GMT") == 1797881405 ? "ok" : "BAD");
    set_season(1797881405);
    printf("season day0 %lld (2026-12-24 is 1798070400)\n", (long long)s_day0);
    const char *out = argc > 2 ? argv[2] : ".";
    char p[512];
    const double at[] = { s_stop[0].dep - 3600, s_stop[0].dep + 1800, 15 * 3600, 22 * 3600, 30 * 3600, 36 * 3600, 60 * 3600 };
    for (int i = 0; i < 7; i++) { snprintf(p, sizeof p, "%s/frame%d.svg", out, i); frame(p, at[i]); }
    /* the whole night and past it, as the demo runs it at x1200 (24 s of night a frame) */
    s_demo = 1; s_speed_i = 3; demo_start();
    for (int f = 0; f < 20000; f++) {
        s_demo_t += 0.02 * SPEEDS[s_speed_i];
        if (s_demo_t > s_stop[s_stops - 1].arr + 20) demo_start();
        draw();
        struct where w; where_now(now_t(), &w);
        float x, y, z; project(w.lat, w.lng, &x, &y, &z);
        if (z < 0.3f && f % 50 == 0) printf("  hidden f%d at %s z %.2f santa %.1f,%.1f view %.1f,%.1f\n", f, s_stop[w.at].city, z, w.lat, w.lng, s_view_lat, s_view_lng);
    }
    printf("night: ok\n");
    audio_load(); music(SND_MUSIC_TITLE); sfx(SND_BELLS, 1);
    for (int f = 0; f < 3000; f++) audio_frame();
    svg = fopen("out/title.svg", "w");
    fprintf(svg, "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 256 256' width='512' height='512'><rect width='256' height='256' fill='#000'/>\n");
    curves = dashes = 0; length = 0;
    draw_title(211);
    fprintf(svg, "</svg>\n"); fclose(svg); svg = 0;
    printf("title: %d curves, %.0f units, %d dashes\n", curves, length, dashes);
    return 0;
}
