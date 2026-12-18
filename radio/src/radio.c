/* radio.c — internet radio on the PiTrex: a list of stations, and the one playing drawn by
 * the beam as an oscilloscope (left channel on X, right on Y, as the oscilloscope music is
 * made to be seen), as a waveform, or as a stereo goniometer.
 *
 * THE NETWORK IS THE MENU'S: the monitor it started (netmon.h) keeps WiFi up while this runs
 * (the image links netmon_client.c, so the menu leaves the radio on), and the connection is
 * the monitor's (netmon_sock.h). The sound goes where the jack's driver sends it: a connected
 * Bluetooth speaker or headphones, otherwise the console's own speaker.
 *
 * THE STATIONS: config/radio.cfg on the card if it is there, otherwise the list this image
 * was built with (stations.cfg, next to the Makefile). One a line, "name|http://address"
 * (https:// too: ../netaudio speaks TLS).
 *
 *   joystick up/down     pick a station (in the list)
 *   button 1             play it / change the picture (playing)
 *   button 2             back to the list (the sound stops)
 *   joystick left/right  the station before / after (playing)
 *   all four held        back to the menu (the SDK)
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "uvm2_pitrex_sound.h"
#include "netmon_client.h"
#include "stream.h"
#include "stations.h"           /* (generated from stations.cfg: STATIONS_DEFAULT) */

uint32_t uvm2_now_us(void);
extern volatile uint8_t  uvm2_cached_buttons;       /* active low, J1 in bits 0-3 */
extern volatile uint32_t uvm2_cached_axes;          /* J1X << 24 | J1Y << 16 */

enum { MAX_STATIONS = 64, NAME_MAX = 40, ADDR_MAX = 200, CFG_MAX = 16384,
       ROWS = 7, STICK = 64, REPEAT_FIRST = 18, REPEAT_EVERY = 6,
       VIS_XY = 0, VIS_WAVE, VIS_GONIO, VISUALS,
       SCOPE_N = 192, TITLE_CHARS = 24, SCROLL_FRAMES = 7 };

static struct { char name[NAME_MAX], url[ADDR_MAX]; } s_station[MAX_STATIONS];
static int s_stations;

/* ── the stations ── */
static void parse_stations(const char *text)
{
    s_stations = 0;
    for (const char *p = text; *p && s_stations < MAX_STATIONS; ) {
        const char *e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        char line[NAME_MAX + ADDR_MAX + 8];
        size_t n = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, n); line[n] = 0;
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        char *bar = strchr(line, '|');
        if (line[0] != '#' && bar && bar > line && bar[1]) {
            *bar = 0;
            snprintf(s_station[s_stations].name, NAME_MAX, "%s", line);
            snprintf(s_station[s_stations].url, ADDR_MAX, "%s", bar + 1);
            s_stations++;
        }
        p += len;
        if (*p) p++;
    }
}

static const char *read_stations(void)
{
    static char text[CFG_MAX + 1];
    static uvm2_sd_file f;
    memset(&f, 0, sizeof f);
    if (uvm2_sd_open("config/radio.cfg", &f)) {
        const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
        uvm2_sd_close(&f);
        text[n] = 0;
        parse_stations(text);
        if (s_stations) return "config/radio.cfg";
    }
    parse_stations(STATIONS_DEFAULT);
    return "built in";
}

/* ── what the font draws: capitals, digits, signs ── */
static void printable(char *dst, size_t max, const char *src)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && o + 1 < max; p++) {
        unsigned char ch = *p;
        if (ch >= 'a' && ch <= 'z') ch = (unsigned char)(ch - 'a' + 'A');
        else if (ch >= 0x80) { if ((ch & 0xC0) == 0x80) continue; ch = '?'; }     /* (a UTF-8 letter: one mark for it) */
        else if (ch < 32 || ch > 126) continue;
        dst[o++] = (char)ch;
    }
    dst[o] = 0;
}
static void text(int x, int y, const char *s, int scale, int bright)
{
    char t[160];
    printable(t, sizeof t, s);
    uvm2_print_text(x, y, t, scale, bright);
}
static void text_centred(int y, const char *s, int scale, int bright)
{
    char t[160];
    printable(t, sizeof t, s);
    const int w = (int)strlen(t) * ((7 * scale) >> 1);
    uvm2_print_text(-w / 2, y, t, scale, bright);
}

/* ── the network, as the monitor says it ── */
static const char *network_line(void)
{
    static char line[40];
    static uint32_t beat, beat_us;
    const struct netmon_table *t = NETMON;
    const uint32_t now = uvm2_now_us();
    if (t->magic != NETMON_MAGIC) return "WIFI IS OFF: MENU SETTINGS > WIFI";
    if (t->beat != beat) { beat = t->beat; beat_us = now; }
    else if ((uint32_t)(now - beat_us) > 1000000u) return "THE NETWORK MONITOR STOPPED";
    switch (t->state) {
    case NETMON_UP:      snprintf(line, sizeof line, "WIFI %d.%d.%d.%d", t->ip[0], t->ip[1], t->ip[2], t->ip[3]); return line;
    case NETMON_STARTING: return "JOINING THE WIFI...";
    case NETMON_FAILED:  return "WIFI FAILED: MENU SETTINGS > WIFI";
    default:             return "WIFI IS OFF: MENU SETTINGS > WIFI";
    }
}
static int bluetooth(void)
{
    const struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    return p->magic == UVM2_PITREX_SOUND_MAGIC && p->on;
}

/* ── the picture of the sound ── */
static void scope(int mode)
{
    static int16_t l[SCOPE_N], r[SCOPE_N];
    const int n = stream_scope(l, r, SCOPE_N);
    int px = 0, py = 0;
    uvm2_draw_intensity(0x5C);
    if (n < 2) {                                    /* nothing heard yet: the trace at rest */
        if (mode == VIS_WAVE) { uvm2_draw_move_abs(-110, -10); uvm2_draw_delta(220, 0); }
        else { uvm2_draw_move_abs(-2, -10); uvm2_draw_delta(4, 0); }
        return;
    }
    for (int i = 0; i < n; i++) {
        int x, y;
        if (mode == VIS_WAVE) { x = -110 + i * 220 / (n - 1); y = -10 + (((int32_t)l[i] + r[i]) * 70 >> 16); }
        else if (mode == VIS_GONIO) { x = ((int32_t)r[i] - l[i]) * 85 >> 16; y = -10 + (((int32_t)l[i] + r[i]) * 85 >> 16); }
        else { x = (int32_t)l[i] * 85 >> 15; y = -10 + ((int32_t)r[i] * 85 >> 15); }
        if (i == 0) uvm2_draw_move_abs(x, y);
        else if (x != px || y != py) {
            if (uvm2_list_room() < 256) break;      /* (the text after it must still fit) */
            uvm2_draw_delta(x - px, y - py);
        }
        px = x; py = y;
    }
}

/* ── the two screens ── */
static int s_cursor, s_top, s_playing = -1, s_visual, s_scroll, s_scroll_frames;
static const char *s_source = "";

static void draw_list(void)
{
    char line[64];
    text_centred(118, "INTERNET RADIO", 4, 0x7F);
    text_centred(92, network_line(), 3, 0x50);
    if (!s_stations) { text_centred(20, "NO STATIONS", 3, 0x60); return; }
    if (s_cursor < s_top) s_top = s_cursor;
    if (s_cursor >= s_top + ROWS) s_top = s_cursor - ROWS + 1;
    for (int i = 0; i < ROWS && s_top + i < s_stations; i++) {
        const int k = s_top + i;
        snprintf(line, sizeof line, "%s%s", k == s_cursor ? "> " : "  ", s_station[k].name);
        text(-118, 62 - i * 20, line, 3, k == s_cursor ? 0x7F : 0x48);
    }
    snprintf(line, sizeof line, "%d STATIONS, %s", s_stations, s_source);
    text_centred(-100, line, 2, 0x40);
    text_centred(-114, "1 PLAY   2 STOP   ALL FOUR: MENU", 2, 0x40);
}

static void draw_playing(void)
{
    char line[64];
    text_centred(122, s_station[s_playing].name, 3, 0x7F);
    switch (stream_state()) {
    case STREAM_CONNECTING: snprintf(line, sizeof line, "%s", stream_message()); break;
    case STREAM_BUFFERING:  snprintf(line, sizeof line, "BUFFERING %d%%", stream_buffer_percent()); break;
    case STREAM_PLAYING:    snprintf(line, sizeof line, "%d KBPS %d KHZ  %s", stream_kbps(), (stream_hz() + 500) / 1000, bluetooth() ? "BLUETOOTH" : "SPEAKER"); break;
    case STREAM_WAITING:    snprintf(line, sizeof line, "%s", stream_message()); break;
    default:               line[0] = 0; break;
    }
    text_centred(104, line, 2, stream_state() == STREAM_WAITING ? 0x7F : 0x50);
    if (stream_state() == STREAM_WAITING) text_centred(90, "TRYING AGAIN SOON", 2, 0x40);
    scope(s_visual);
    /* what is playing, scrolled when it does not fit */
    char t[160];
    printable(t, sizeof t, stream_title()[0] ? stream_title() : stream_station_name());
    const int len = (int)strlen(t);
    if (len <= TITLE_CHARS) { s_scroll = 0; text_centred(-108, t, 3, 0x68); return; }
    char shown[TITLE_CHARS + 1];
    const int period = len + 6;                     /* (six blanks between the end and the start again) */
    for (int i = 0; i < TITLE_CHARS; i++) {
        const int at = (s_scroll + i) % period;
        shown[i] = at < len ? t[at] : ' ';
    }
    shown[TITLE_CHARS] = 0;
    uvm2_print_text(-(TITLE_CHARS * 10) / 2, -108, shown, 3, 0x68);
    if (++s_scroll_frames >= SCROLL_FRAMES) { s_scroll_frames = 0; s_scroll = (s_scroll + 1) % period; }
}

static void play(int k)
{
    s_playing = k;
    s_scroll = s_scroll_frames = 0;
    netlog("radio: station %d, %s", k, s_station[k].name);
    stream_play(s_station[k].url, 0);
}

int main(void)
{
    uint8_t buttons = 0xFF, was = 0xFF;
    uint32_t axes = 0;
    int held_y = 0, held_x = 0, repeat = 0;
    s_source = read_stations();
    netlog("radio: %d stations (%s)", s_stations, s_source);
    for (;;) {
        /* the controls: a button counts when it goes down, the stick repeats while held */
        const uint8_t down = (uint8_t)(was & ~buttons & 0x0Fu);
        was = buttons;
        const int sx = (int8_t)(axes >> 24), sy = (int8_t)(axes >> 16);
        const int dy = sy > STICK ? -1 : sy < -STICK ? 1 : 0, dx = sx > STICK ? 1 : sx < -STICK ? -1 : 0;
        int step_y = 0, step_x = 0;
        if (dy != held_y || dx != held_x) { held_y = dy; held_x = dx; repeat = REPEAT_FIRST; step_y = dy; step_x = dx; }
        else if ((dy || dx) && --repeat <= 0) { repeat = REPEAT_EVERY; step_y = dy; step_x = dx; }

        if (s_playing < 0) {
            if (s_stations) {
                s_cursor = (s_cursor + step_y + s_stations) % s_stations;
                if (down & 1u) play(s_cursor);
            }
        } else {
            if (down & 1u) s_visual = (s_visual + 1) % VISUALS;
            if (step_x && held_x && repeat == REPEAT_FIRST) {       /* (once per push: changing station is slow) */
                s_cursor = (s_playing + step_x + s_stations) % s_stations;
                play(s_cursor);
            }
            if (down & 2u) { stream_stop(); s_playing = -1; }
        }

        stream_poll();
        if (s_playing < 0) draw_list(); else draw_playing();

        uvm2_frame_end();
        axes = uvm2_cached_axes;        /* (the beam's core reads the console between its frames: soundtest.c) */
        buttons = uvm2_cached_buttons;
        uvm2_frame_begin();
        netmon_poll();
        stream_poll();                   /* (twice a frame: the jack is kept ahead even when the picture is slow) */
    }
}
