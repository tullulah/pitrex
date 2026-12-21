/* santa_web.c -- the SDK calls the Santa Tracker makes, on the web's simulator
 * (vectrex-studio-web sim-player.tsx), as hardware/pitrex/abisal/src/web/abisal_web.c does for
 * Abisal: the pen, the strokes and curves (baked into short straight pieces), the frame and the
 * input on top of the simulator's v_* contract (pitrex-sim/sdk_host.c).
 *
 * Beside those: the card is the module's file system (the sounds preloaded under /santa/), the
 * jack a ring the page drains at 32 kHz (jack_render_lr, as aae-src/sndhrdw/jack_sim.c), and the
 * time the browser's. No network: santa.c, built with SANTA_WEB, flies its built-in route.
 *
 * WHAT IS NOT THE CONSOLE: the beam, its timing and its cost (uvm2_list_cycles is 0 here). */
#include <emscripten.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "vectrex/vectrexInterface.h"
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_config.h"
#include "uvm2_input.h"

#define V_PER_UNIT 127.f
#define BAKE_PIECES 8

uvm2_stats_t uvm2_stats;
volatile uint32_t uvm2_cached_axes;
volatile uint8_t  uvm2_cached_buttons = 0xFF;
volatile int uvm2_have_calibration = 1;
volatile int uvm2_curve_bent = 1;
volatile float uvm2_bent_speed = 1.f;
volatile int32_t uvm2_setting_audio = 0;

/* ── the time ── */
EM_JS(double, js_unix_time, (void), { return Date.now() / 1000; });
int64_t santa_web_unix_time(void) { return (int64_t)js_unix_time(); }

/* ── the pen ── */
static float s_px, s_py;
static int   s_z = 0x7F;
static void line_to(float x, float y)
{
    if (s_z > 0 && (x != s_px || y != s_py))
        v_directDraw32((int32_t)lroundf(s_px * V_PER_UNIT), (int32_t)lroundf(s_py * V_PER_UNIT),
                       (int32_t)lroundf(x * V_PER_UNIT), (int32_t)lroundf(y * V_PER_UNIT), (uint8_t)s_z);
    s_px = x; s_py = y;
}
void uvm2_draw_reset(void)               { s_px = s_py = 0.f; }
void uvm2_draw_penup(void)               { }
void uvm2_draw_intensity(int b)          { s_z = b < 0 ? 0 : b > 127 ? 127 : b; }
void uvm2_draw_move_abs(int x, int y)    { s_px = (float)x; s_py = (float)y; }
void uvm2_draw_move(int dx, int dy)      { s_px += (float)dx; s_py += (float)dy; }
void uvm2_draw_delta(int dx, int dy)     { line_to(s_px + (float)dx, s_py + (float)dy); }
void uvm2_draw_move_q4(int dx, int dy)   { s_px += dx / 16.f; s_py += dy / 16.f; }
void uvm2_draw_delta_q4(int dx, int dy)  { line_to(s_px + dx / 16.f, s_py + dy / 16.f); }
void uvm2_draw_move_abs_q4(int x, int y) { s_px = x / 16.f; s_py = y / 16.f; }
void uvm2_draw_curves_long(void)         { }
uint32_t uvm2_list_cycles(void)          { return 0; }

static int polyline(const float *x, const float *y, int n)
{
    if (n < 2) return 0;
    s_px = x[0]; s_py = y[0];
    for (int i = 1; i < n; i++) line_to(x[i], y[i]);
    return n - 1;
}
static void cubic_to(float ax, float ay, float c1x, float c1y, float c2x, float c2y, float bx, float by)
{
    for (int k = 1; k <= BAKE_PIECES; k++) {
        const float t = (float)k / BAKE_PIECES, u = 1.f - t;
        line_to(u * u * u * ax + 3 * u * u * t * c1x + 3 * u * t * t * c2x + t * t * t * bx,
                u * u * u * ay + 3 * u * u * t * c1y + 3 * u * t * t * c2y + t * t * t * by);
    }
}
int uvm2_draw_bezier(const float *x, const float *y, int n)
{
    if (n < 4) return polyline(x, y, n);
    s_px = x[0]; s_py = y[0];
    for (int i = 0; i + 3 < n; i += 3)
        cubic_to(x[i], y[i], x[i + 1], y[i + 1], x[i + 2], y[i + 2], x[i + 3], y[i + 3]);
    return n / 3;
}
#define BZ_MAX 2048
static float s_bx[BZ_MAX], s_by[BZ_MAX];
static int   s_bn;
static void bz_put(float x, float y) { if (s_bn < BZ_MAX) { s_bx[s_bn] = x; s_by[s_bn] = y; s_bn++; } }
void uvm2_bz_begin(void)             { s_bn = 0; }
void uvm2_bz_line(float x, float y)  { bz_put(x, y); }
void uvm2_bz_fn(void (*f)(void *ctx, float t, float *x, float *y), void *ctx, float t0, float t1, int nseg)
{
    const int pieces = (nseg > 0 ? nseg : 1) * BAKE_PIECES;
    for (int k = s_bn ? 1 : 0; k <= pieces; k++) {
        float x, y;
        f(ctx, t0 + (t1 - t0) * (float)k / (float)pieces, &x, &y);
        bz_put(x, y);
    }
}
int uvm2_bz_draw(void) { return polyline(s_bx, s_by, s_bn); }
/* Catmull-Rom through the points, as uvm2_draw.c's (abisal_web.c's copy) */
int uvm2_draw_spline(const float *x, const float *y, int n)
{
    if (n < 3) return polyline(x, y, n);
    const int closed = x[0] == x[n - 1] && y[0] == y[n - 1];
    s_px = x[0]; s_py = y[0];
    for (int i = 0; i + 1 < n; i++) {
        const float ax = x[i], ay = y[i], bx = x[i + 1], by = y[i + 1];
        if (ax == bx && ay == by) continue;
        int ip = i - 1, in = i + 2;
        if (ip < 0) ip = closed ? n - 2 : -1;
        if (in > n - 1) in = closed ? 1 : -1;
        float t0x = 0, t0y = 0, t1x = 0, t1y = 0;
        if (ip >= 0 && !(x[ip] == ax && y[ip] == ay)) { t0x = (bx - x[ip]) / 2; t0y = (by - y[ip]) / 2; }
        if (in >= 0 && !(x[in] == bx && y[in] == by)) { t1x = (x[in] - ax) / 2; t1y = (y[in] - ay) / 2; }
        cubic_to(ax, ay, ax + t0x / 3, ay + t0y / 3, bx - t1x / 3, by - t1y / 3, bx, by);
    }
    return n - 1;
}

/* ── the frame and the input ── */
void uvm2_set_refresh(unsigned hz)     { v_setRefresh((int)hz); }
void uvm2_input_set_analog(int on)     { v_setAnalog(on); }
uint32_t uvm2_now_us(void)             { return v_millis() * 1000u; }
void uvm2_frame_end(void)              { v_WaitRecal(); }
void uvm2_frame_begin(void)
{
    const uint8_t b = v_readButtons();
    v_readJoystick1Analog();
    uvm2_cached_buttons = (uint8_t)~b;
    uvm2_cached_axes = (uint32_t)(uint8_t)currentJoy1X << 24 | (uint32_t)(uint8_t)currentJoy1Y << 16;
    s_px = s_py = 0.f;
}
void uvm2_config_game(const char *name, unsigned settings) { (void)name; (void)settings; }
void uvm2_config_title(const char *title) { (void)title; }
int  uvm2_config_load(void)   { return 1; }
int  uvm2_config_wizard(void) { return 0; }

/* ── the card: the module's file system (the sounds are preloaded at /santa/) ── */
/* the settings (config/...) are kept in the browser's localStorage, under the path */
EM_JS(int, js_ls_get, (const char *key, unsigned char *buf, int max), {
    const v = localStorage.getItem("santa:" + UTF8ToString(key));
    if (v === null) return 0;
    const n = Math.min(v.length, max);
    for (let i = 0; i < n; i++) HEAPU8[buf + i] = v.charCodeAt(i) & 255;
    return n;
});
EM_JS(void, js_ls_set, (const char *key, const unsigned char *buf, int n), {
    let s = "";
    for (let i = 0; i < n; i++) s += String.fromCharCode(HEAPU8[buf + i]);
    try { localStorage.setItem("santa:" + UTF8ToString(key), s); } catch (e) {}
});
EM_JS_DEPS(santa_web_ls, "$UTF8ToString");
uint32_t uvm2_sd_read(const char *path, unsigned char *buf, uint32_t max)
{
    if (strncmp(path, "config/", 7) == 0) return (uint32_t)js_ls_get(path, buf, (int)max);
    char p[128];
    snprintf(p, sizeof p, "/%s", path);
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    const size_t n = fread(buf, 1, max, f);
    fclose(f);
    return (uint32_t)n;
}
int uvm2_sd_write(const char *path, const unsigned char *buf, uint32_t n)
{
    if (strncmp(path, "config/", 7) != 0) return 0;     /* (the route's cache: nothing to keep here) */
    js_ls_set(path, buf, (int)n);
    return 1;
}

/* ── the jack: what the game writes, drained by the page (sim-player.tsx, jack_render_lr) ── */
#define JACK_RATE 32000
#define RING (1 << 15)
static int16_t s_ring[RING];
static uint32_t s_wr, s_rd;
#define OUT_MAX 4096
static int16_t s_out[OUT_MAX * 2];
int uvm2_jack_init(void) { return 1; }
int uvm2_jack_space(void) { return (int)(RING - 1 - (s_wr - s_rd)); }
void uvm2_jack_write(const int16_t *s, int n)
{
    for (int i = 0; i < n && s_wr - s_rd < RING - 1; i++) s_ring[s_wr++ & (RING - 1)] = s[i];
}
EMSCRIPTEN_KEEPALIVE int jack_rate(void) { return JACK_RATE; }
EMSCRIPTEN_KEEPALIVE int16_t *jack_buffer(void) { return s_out; }
EMSCRIPTEN_KEEPALIVE void jack_render_lr(int n)
{
    if (n > OUT_MAX) n = OUT_MAX;
    for (int i = 0; i < n; i++) {
        const int16_t v = s_rd != s_wr ? s_ring[s_rd++ & (RING - 1)] : 0;
        s_out[2 * i] = s_out[2 * i + 1] = v;
    }
}

void uvm2_game_settings(void) __attribute__((weak));
void uvm2_game_settings(void) { }
