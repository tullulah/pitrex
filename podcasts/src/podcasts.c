/* podcasts.c — podcasts on the PiTrex: a list of podcasts, the episodes of the one picked (its
 * RSS feed, read as it arrives: ../netaudio/src/feed.c), and the one playing, with its place
 * kept so it can be left and taken up again, drawn by the beam as the radio draws a station.
 *
 * THE NETWORK IS THE MENU'S, as for the radio: the monitor keeps WiFi up (this image links
 * netmon_client.c), the connection is the monitor's, and ../netaudio speaks HTTP and HTTPS over
 * it (almost every podcast is https now). The sound goes to a connected Bluetooth speaker or
 * headphones, otherwise to the console's own speaker.
 *
 * THE PODCASTS: config/podcasts.cfg on the card if it is there, otherwise the list this image
 * was built with (podcasts.cfg, next to the Makefile). One a line, "name|feed address". The
 * episodes must be MP3 (most are; AAC ones are said to be so).
 *
 * THE PLACES: config/podcasts.pos on the card, a line per episode begun (its place, and whether
 * it was heard to the end), written when an episode is paused, left or ends, and every few
 * minutes while one plays.
 *
 *   list      up/down a podcast        1 its episodes
 *   episodes  up/down an episode       1 play (from where it was left)   3 from the start
 *             2 back to the podcasts
 *   playing   1 pause / go on          2 back to the episodes            3 the picture
 *             left/right  -15 s / +30 s       down/up  -5 / +5 minutes
 *             (held, the jumps add up, and the place is asked for once the stick is let go)
 *   all four held: back to the menu (the SDK)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "uvm2_pitrex_sound.h"
#include "netmon_client.h"
#include "http.h"
#include "feed.h"
#include "stream.h"
#include "podcasts_list.h"      /* (generated from podcasts.cfg: PODCASTS_DEFAULT) */

uint32_t uvm2_now_us(void);
extern volatile uint8_t  uvm2_cached_buttons;       /* active low, J1 in bits 0-3 */
extern volatile uint32_t uvm2_cached_axes;          /* J1X << 24 | J1Y << 16 */

enum { MAX_PODCASTS = 64, NAME_MAX = 48, CFG_MAX = 16384,
       LIST_ROWS = 7, EP_ROWS = 8, STICK = 64, REPEAT_FIRST = 18, REPEAT_EVERY = 6,
       VIS_XY = 0, VIS_WAVE, VIS_GONIO, VISUALS,
       SCOPE_N = 160, TITLE_CHARS = 24, ROW_CHARS = 30, SCROLL_FRAMES = 7,
       FEED_STALL_US = 20000000, SAVE_EVERY_US = 300000000,
       JUMP_SHORT_BACK = 15000, JUMP_SHORT_ON = 30000, JUMP_LONG = 300000,
       MAX_PLACES = 200 };

static struct { char name[NAME_MAX], url[FEED_URL]; } s_pod[MAX_PODCASTS];
static int s_pods;
static const char *s_source = "";

/* ── the podcasts ── */
static void parse_list(const char *text)
{
    s_pods = 0;
    for (const char *p = text; *p && s_pods < MAX_PODCASTS; ) {
        const char *e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p) : strlen(p);
        static char line[NAME_MAX + FEED_URL + 8];
        size_t n = len < sizeof line - 1 ? len : sizeof line - 1;
        memcpy(line, p, n); line[n] = 0;
        while (n && (line[n - 1] == '\r' || line[n - 1] == ' ')) line[--n] = 0;
        char *bar = strchr(line, '|');
        if (line[0] != '#' && bar && bar > line && bar[1]) {
            *bar = 0;
            snprintf(s_pod[s_pods].name, NAME_MAX, "%s", line);
            snprintf(s_pod[s_pods].url, FEED_URL, "%s", bar + 1);
            s_pods++;
        }
        p += len;
        if (*p) p++;
    }
}
static const char *read_list(void)
{
    static char text[CFG_MAX + 1];
    static uvm2_sd_file f;
    memset(&f, 0, sizeof f);
    if (uvm2_sd_open("config/podcasts.cfg", &f)) {
        const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
        uvm2_sd_close(&f);
        text[n] = 0;
        parse_list(text);
        if (s_pods) return "config/podcasts.cfg";
    }
    parse_list(PODCASTS_DEFAULT);
    return "built in";
}

/* ── the places kept ── */
#define PLACES_FILE "config/podcasts.pos"
struct place { uint32_t id, byte, ms, audio_from, heard; };
static struct place s_place[MAX_PLACES];
static int s_places;

static uint32_t fnv(uint32_t h, const char *s) { for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u; return h; }
/* AN EPISODE IS ITS FEED, ITS TITLE AND ITS DATE: not its address, which trackers may
 * change from one reading of the feed to the next */
static uint32_t episode_id(const char *feed_url, const struct feed_item *it)
{
    return fnv(fnv(fnv(2166136261u, feed_url), it->title), it->date);
}
static struct place *place_of(uint32_t id)
{
    for (int i = 0; i < s_places; i++) if (s_place[i].id == id) return &s_place[i];
    return 0;
}
static void places_load(void)
{
    static char text[MAX_PLACES * 48 + 1];
    static uvm2_sd_file f;
    memset(&f, 0, sizeof f);
    s_places = 0;
    if (!uvm2_sd_open(PLACES_FILE, &f)) return;
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, sizeof text - 1);
    uvm2_sd_close(&f);
    text[n] = 0;
    for (char *p = text; *p && s_places < MAX_PLACES; ) {
        struct place q;
        unsigned long a, b, c, d, e;
        if (sscanf(p, "%lx %lu %lu %lu %lu", &a, &b, &c, &d, &e) == 5) {
            q.id = (uint32_t)a; q.byte = (uint32_t)b; q.ms = (uint32_t)c; q.audio_from = (uint32_t)d; q.heard = (uint32_t)e;
            s_place[s_places++] = q;
        }
        char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    netlog("podcasts: %d places kept", s_places);
}
static void places_save(void)
{
    static char text[MAX_PLACES * 48 + 1];
    int o = 0;
    for (int i = 0; i < s_places; i++)
        o += snprintf(text + o, sizeof text - (size_t)o, "%08lx %lu %lu %lu %lu\n", (unsigned long)s_place[i].id,
                      (unsigned long)s_place[i].byte, (unsigned long)s_place[i].ms, (unsigned long)s_place[i].audio_from,
                      (unsigned long)s_place[i].heard);
    if (!uvm2_sd_write(PLACES_FILE, (const unsigned char *)text, (uint32_t)o)) netlog("podcasts: the places could not be written");
}
/* the newest last: when full, the oldest goes */
static void place_set(uint32_t id, uint32_t byte, uint32_t ms, uint32_t audio_from, uint32_t heard)
{
    struct place *q = place_of(id);
    if (q) { const int i = (int)(q - s_place); memmove(q, q + 1, (size_t)(s_places - i - 1) * sizeof *q); s_places--; }
    if (s_places == MAX_PLACES) { memmove(s_place, s_place + 1, (size_t)(MAX_PLACES - 1) * sizeof *s_place); s_places--; }
    s_place[s_places++] = (struct place){ id, byte, ms, audio_from, heard };
}

/* ── what the font draws: capitals, digits, signs ── */
/* A LETTER OF LATIN-1 WITH ITS ACCENT TAKEN OFF (the feeds in Spanish are full of them; the
 * font has none), the usual typographic marks as their plain ones, anything else one '?' */
static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
static void printable(char *dst, size_t max, const char *src)
{
    size_t o = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && o + 1 < max; ) {
        unsigned cp = *p++;
        if (cp >= 0x80) {                                   /* UTF-8 */
            int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : cp >= 0xC0 ? 1 : 0;
            cp &= more == 3 ? 0x07 : more == 2 ? 0x0F : 0x1F;
            for (; more && (*p & 0xC0) == 0x80; more--) cp = cp << 6 | (*p++ & 0x3F);
        }
        char ch;
        if (cp < 0x80) ch = (char)cp;
        else if (cp >= 0xC0 && cp <= 0xFF) ch = latin1[cp - 0xC0];
        else if (cp == 0x2018 || cp == 0x2019 || cp == 0xB4) ch = '\'';
        else if (cp == 0x201C || cp == 0x201D || cp == 0xAB || cp == 0xBB) ch = '"';
        else if (cp == 0x2013 || cp == 0x2014) ch = '-';
        else if (cp == 0xBF) ch = '?';
        else if (cp == 0xA1) ch = '!';
        else if (cp == 0x2026) { if (o + 3 < max) { memcpy(dst + o, "...", 3); o += 3; } continue; }
        else if (cp == 0xA0) ch = ' ';
        else ch = '?';
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (ch < 32 || ch > 126) continue;
        dst[o++] = ch;
    }
    dst[o] = 0;
}
static int text_w(const char *t, int scale) { return (int)strlen(t) * ((7 * scale) >> 1); }
static void text(int x, int y, const char *s, int scale, int bright)
{
    char t[200];
    printable(t, sizeof t, s);
    uvm2_print_text(x, y, t, scale, bright);
}
static void text_centred(int y, const char *s, int scale, int bright)
{
    char t[200];
    printable(t, sizeof t, s);
    uvm2_print_text(-text_w(t, scale) / 2, y, t, scale, bright);
}
/* at most `chars` of it, scrolled when it does not fit (`scroll` counts frames) */
static void text_scrolled(int x, int y, const char *s, int chars, int scale, int bright, int scroll, int centred)
{
    char t[200];
    printable(t, sizeof t, s);
    const int len = (int)strlen(t);
    if (len <= chars) { uvm2_print_text(centred ? -text_w(t, scale) / 2 : x, y, t, scale, bright); return; }
    char shown[64];
    const int period = len + 6, at0 = (scroll / SCROLL_FRAMES) % period;
    for (int i = 0; i < chars && i < (int)sizeof shown - 1; i++) {
        const int at = (at0 + i) % period;
        shown[i] = at < len ? t[at] : ' ';
    }
    shown[chars] = 0;
    uvm2_print_text(centred ? -(chars * ((7 * scale) >> 1)) / 2 : x, y, shown, scale, bright);
}
static void clock_text(char *dst, size_t max, uint32_t ms)
{
    const uint32_t s = ms / 1000u;
    if (s >= 3600u) snprintf(dst, max, "%lu:%02lu:%02lu", (unsigned long)(s / 3600u), (unsigned long)(s / 60u % 60u), (unsigned long)(s % 60u));
    else snprintf(dst, max, "%lu:%02lu", (unsigned long)(s / 60u), (unsigned long)(s % 60u));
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
    case NETMON_UP:       snprintf(line, sizeof line, "WIFI %d.%d.%d.%d", t->ip[0], t->ip[1], t->ip[2], t->ip[3]); return line;
    case NETMON_STARTING: return "JOINING THE WIFI...";
    case NETMON_FAILED:   return "WIFI FAILED: MENU SETTINGS > WIFI";
    default:              return "WIFI IS OFF: MENU SETTINGS > WIFI";
    }
}
static int bluetooth(void)
{
    const struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    return p->magic == UVM2_PITREX_SOUND_MAGIC && p->on;
}

/* ── the feed ── */
static struct feed s_feed;
static int s_feed_of = -1;                  /* the podcast it is of */
enum { F_NONE, F_LOADING, F_READY, F_FAILED };
static int s_feed_state;
static char s_feed_error[64];

static void feed_load(int k)
{
    if (stream_state() != STREAM_IDLE) stream_stop();
    feed_begin(&s_feed);
    s_feed_of = k;
    s_feed_state = F_LOADING;
    s_feed_error[0] = 0;
    netlog("podcasts: the feed of %s", s_pod[k].name);
    const struct http_request r = { s_pod[k].url, 0, 0 };
    if (!http_get(&r)) { s_feed_state = F_FAILED; snprintf(s_feed_error, sizeof s_feed_error, "%s", http_message()); }
}
static void feed_poll(void)
{
    if (s_feed_state != F_LOADING) return;
    const int st = http_poll();
    static char b[4096];
    for (int rounds = 0; rounds < 16 && !feed_full(&s_feed); rounds++) {   /* (64 KB a call at most: the picture goes on) */
        const int n = http_read(b, sizeof b);
        if (n <= 0) break;
        feed_put(&s_feed, b, n);
    }
    const int done = feed_full(&s_feed) || (st == HTTP_DONE && !http_available());
    if (st == HTTP_FAILED) snprintf(s_feed_error, sizeof s_feed_error, "%s", http_message());
    else if (!done && (st == HTTP_BODY || st == HTTP_DONE) && (int32_t)(uvm2_now_us() - http_last_byte_us()) > FEED_STALL_US)
        snprintf(s_feed_error, sizeof s_feed_error, "THE FEED STOPPED COMING");
    if (s_feed_error[0]) { http_close(); s_feed_state = F_FAILED; return; }
    if (!done) return;
    http_close();
    if (!s_feed.items) { snprintf(s_feed_error, sizeof s_feed_error, "NO EPISODES WITH SOUND IN IT"); s_feed_state = F_FAILED; return; }
    s_feed_state = F_READY;
    netlog("podcasts: \"%s\", %d episodes from %lu bytes", s_feed.title, s_feed.items, (unsigned long)s_feed.read);
}

/* ── the episode playing ── */
static int s_ep = -1;                       /* in s_feed */
static uint32_t s_ep_id;
static int32_t s_pending;                   /* a jump being gathered while the stick is held, ms */
static uint32_t s_saved_us;

static uint32_t episode_ms(const struct feed_item *it)
{
    const uint32_t d = stream_duration_ms();
    return d ? d : it->seconds * 1000u;
}
static void keep_place(void)
{
    if (s_ep < 0) return;
    const int st = stream_state();
    if (st == STREAM_IDLE) return;
    const uint32_t ms = stream_position_ms(), dur = episode_ms(&s_feed.item[s_ep]);
    const int heard = st == STREAM_ENDED || (dur && ms + 30000u >= dur);
    place_set(s_ep_id, heard ? 0 : stream_byte(), heard ? 0 : ms, stream_audio_from(), (uint32_t)heard);
    places_save();
    s_saved_us = uvm2_now_us();
}
static void play(int i, int from_start)
{
    const struct feed_item *it = &s_feed.item[i];
    s_ep = i;
    s_ep_id = episode_id(s_pod[s_feed_of].url, it);
    s_pending = 0;
    struct stream_start at = { 0, 0, 0, 0 };
    const struct place *q = place_of(s_ep_id);
    if (q && !q->heard && !from_start) { at.byte = q->byte; at.ms = q->ms; at.audio_from = q->audio_from; }
    netlog("podcasts: \"%s\" from %lu ms", it->title, (unsigned long)at.ms);
    stream_play(it->url, &at);
    s_saved_us = uvm2_now_us();
}
static void leave_episode(void)
{
    keep_place();
    stream_stop();
    s_ep = -1;
}

/* ── the picture of the sound (as the radio's, smaller: the episode's place is above it) ── */
static void scope(int mode)
{
    static int16_t l[SCOPE_N], r[SCOPE_N];
    const int n = stream_scope(l, r, SCOPE_N);
    int px = 0, py = 0;
    const int cy = -30;
    uvm2_draw_intensity(0x58);
    if (n < 2) {
        if (mode == VIS_WAVE) { uvm2_draw_move_abs(-100, cy); uvm2_draw_delta(200, 0); }
        else { uvm2_draw_move_abs(-2, cy); uvm2_draw_delta(4, 0); }
        return;
    }
    for (int i = 0; i < n; i++) {
        int x, y;
        if (mode == VIS_WAVE) { x = -100 + i * 200 / (n - 1); y = cy + (((int32_t)l[i] + r[i]) * 55 >> 16); }
        else if (mode == VIS_GONIO) { x = ((int32_t)r[i] - l[i]) * 65 >> 16; y = cy + (((int32_t)l[i] + r[i]) * 65 >> 16); }
        else { x = (int32_t)l[i] * 60 >> 15; y = cy + ((int32_t)r[i] * 60 >> 15); }
        if (i == 0) uvm2_draw_move_abs(x, y);
        else if (x != px || y != py) {
            if (uvm2_list_room() < 256) break;
            uvm2_draw_delta(x - px, y - py);
        }
        px = x; py = y;
    }
}

/* ── the screens ── */
enum { SCR_LIST, SCR_EPISODES, SCR_PLAYING };
static int s_screen, s_cursor, s_top, s_ep_cursor, s_ep_top, s_visual, s_frame;

static void draw_list(void)
{
    char line[80];
    text_centred(118, "PODCASTS", 4, 0x7F);
    text_centred(92, network_line(), 3, 0x50);
    if (!s_pods) { text_centred(20, "NO PODCASTS", 3, 0x60); return; }
    if (s_cursor < s_top) s_top = s_cursor;
    if (s_cursor >= s_top + LIST_ROWS) s_top = s_cursor - LIST_ROWS + 1;
    for (int i = 0; i < LIST_ROWS && s_top + i < s_pods; i++) {
        const int k = s_top + i;
        snprintf(line, sizeof line, "%s%s", k == s_cursor ? "> " : "  ", s_pod[k].name);
        text(-118, 62 - i * 20, line, 3, k == s_cursor ? 0x7F : 0x48);
    }
    snprintf(line, sizeof line, "%d PODCASTS, %s", s_pods, s_source);
    text_centred(-100, line, 2, 0x40);
    text_centred(-114, "1 EPISODES   ALL FOUR: MENU", 2, 0x40);
}

static void episode_meta(char *line, size_t max, const struct feed_item *it, uint32_t id)
{
    char dur[16] = "", state[24] = "NEW";
    if (it->seconds) snprintf(dur, sizeof dur, "%lu MIN", (unsigned long)((it->seconds + 30u) / 60u));
    const struct place *q = place_of(id);
    if (q && q->heard) snprintf(state, sizeof state, "HEARD");
    else if (q) {
        char c[16];
        if (it->seconds && it->seconds * 1000u > q->ms) { clock_text(c, sizeof c, it->seconds * 1000u - q->ms); snprintf(state, sizeof state, "%s LEFT", c); }
        else { clock_text(c, sizeof c, q->ms); snprintf(state, sizeof state, "AT %s", c); }
    }
    snprintf(line, max, "%s  %s  %s", it->date, dur, state);
}

static void draw_episodes(void)
{
    char line[96];
    text_scrolled(0, 120, s_feed_state == F_READY && s_feed.title[0] ? s_feed.title : s_pod[s_feed_of].name, 24, 3, 0x7F, s_frame, 1);
    if (s_feed_state == F_LOADING) {
        text_centred(40, http_message(), 2, 0x60);
        snprintf(line, sizeof line, "READING THE FEED: %d EPISODES, %lu KB", s_feed.items, (unsigned long)(s_feed.read / 1024u));
        text_centred(20, line, 2, 0x50);
        text_centred(-114, "2 BACK", 2, 0x40);
        return;
    }
    if (s_feed_state == F_FAILED) {
        text_centred(40, s_feed_error, 2, 0x7F);
        text_centred(20, network_line(), 2, 0x50);
        text_centred(-114, "1 TRY AGAIN   2 BACK", 2, 0x40);
        return;
    }
    /* A TITLE A ROW, AND THE REST ONLY FOR THE ONE PICKED: a line of date, length and state
     * under every title was too small to read and too much to draw (the frame's list of
     * commands ran out and its end was not drawn, 2026-12-08). An episode heard is dimmer. */
    if (s_ep_cursor < s_ep_top) s_ep_top = s_ep_cursor;
    if (s_ep_cursor >= s_ep_top + EP_ROWS) s_ep_top = s_ep_cursor - EP_ROWS + 1;
    for (int i = 0; i < EP_ROWS && s_ep_top + i < s_feed.items; i++) {
        const int k = s_ep_top + i;
        const struct feed_item *it = &s_feed.item[k];
        const int y = 92 - i * 20;
        if (k == s_ep_cursor) { text(-124, y, ">", 2, 0x7F); text_scrolled(-112, y, it->title, ROW_CHARS, 2, 0x7F, s_frame, 0); continue; }
        const struct place *q = place_of(episode_id(s_pod[s_feed_of].url, it));
        char t[200]; printable(t, sizeof t, it->title);
        if ((int)strlen(t) > ROW_CHARS) t[ROW_CHARS] = 0;
        uvm2_print_text(-112, y, t, 2, q && q->heard ? 0x30 : 0x50);
    }
    episode_meta(line, sizeof line, &s_feed.item[s_ep_cursor], episode_id(s_pod[s_feed_of].url, &s_feed.item[s_ep_cursor]));
    text_centred(-80, line, 2, 0x68);
    text_centred(-110, "1 PLAY  3 START  2 BACK", 2, 0x40);
}

static void draw_playing(void)
{
    char line[96], a[16], b[16];
    const struct feed_item *it = &s_feed.item[s_ep];
    text_scrolled(0, 122, s_feed.title, 30, 2, 0x50, s_frame, 1);
    text_scrolled(0, 104, it->title, TITLE_CHARS, 3, 0x7F, s_frame, 1);
    const int st = stream_state();
    const uint32_t dur = episode_ms(it);
    int64_t pos = (int64_t)stream_position_ms() + s_pending;
    if (pos < 0) pos = 0;
    if (dur && pos > dur) pos = dur;
    clock_text(a, sizeof a, (uint32_t)pos);
    if (dur) clock_text(b, sizeof b, dur); else snprintf(b, sizeof b, "?");
    switch (st) {
    case STREAM_CONNECTING: snprintf(line, sizeof line, "%s", stream_message()); break;
    case STREAM_BUFFERING:  snprintf(line, sizeof line, "BUFFERING %d%%  %s / %s", stream_buffer_percent(), a, b); break;
    case STREAM_PLAYING:    snprintf(line, sizeof line, "%s / %s  %s", a, b, bluetooth() ? "BLUETOOTH" : "SPEAKER"); break;
    case STREAM_PAUSED:     snprintf(line, sizeof line, "PAUSED  %s / %s", a, b); break;
    case STREAM_ENDED:      snprintf(line, sizeof line, "THE END  1 FROM THE START"); break;
    case STREAM_WAITING:    snprintf(line, sizeof line, "%s", stream_message()); break;
    default:                line[0] = 0; break;
    }
    if (s_pending) { char d[16]; clock_text(d, sizeof d, (uint32_t)(s_pending < 0 ? -s_pending : s_pending)); snprintf(line, sizeof line, "TO %s / %s  (%c%s)", a, b, s_pending < 0 ? '-' : '+', d); }
    text_centred(84, line, 2, st == STREAM_WAITING ? 0x7F : 0x60);
    if (st == STREAM_WAITING) text_centred(70, "TRYING AGAIN SOON", 2, 0x40);
    else if (dur) {                                 /* where in it: a line, and a mark */
        const int w = 200, x = (int)((int64_t)w * pos / dur);
        uvm2_draw_intensity(0x40);
        uvm2_draw_move_abs(-100, 70); uvm2_draw_delta(w, 0);
        uvm2_draw_intensity(0x7F);
        uvm2_draw_move_abs(-100 + x, 66); uvm2_draw_delta(0, 8);
    }
    scope(s_visual);
    text_centred(-104, "1 PAUSE  2 BACK  3 PICTURE", 2, 0x40);
    text_centred(-116, "<> -15S +30S   V^ -5 +5 MIN", 2, 0x40);
}

int main(void)
{
    uint8_t buttons = 0xFF, was = 0xFF;
    uint32_t axes = 0;
    int held_y = 0, held_x = 0, repeat = 0;
    s_source = read_list();
    places_load();
    netlog("podcasts: %d podcasts (%s)", s_pods, s_source);
    for (;;) {
        const uint8_t down = (uint8_t)(was & ~buttons & 0x0Fu);
        was = buttons;
        const int sx = (int8_t)(axes >> 24), sy = (int8_t)(axes >> 16);
        const int dy = sy > STICK ? -1 : sy < -STICK ? 1 : 0, dx = sx > STICK ? 1 : sx < -STICK ? -1 : 0;
        int step_y = 0, step_x = 0;
        if (dy != held_y || dx != held_x) { held_y = dy; held_x = dx; repeat = REPEAT_FIRST; step_y = dy; step_x = dx; }
        else if ((dy || dx) && --repeat <= 0) { repeat = REPEAT_EVERY; step_y = dy; step_x = dx; }

        switch (s_screen) {
        case SCR_LIST:
            if (s_pods) {
                s_cursor = (s_cursor + step_y + s_pods) % s_pods;
                if (down & 1u) {
                    if (s_feed_of != s_cursor || s_feed_state != F_READY) { feed_load(s_cursor); s_ep_cursor = s_ep_top = 0; }
                    s_screen = SCR_EPISODES;
                }
            }
            break;
        case SCR_EPISODES:
            if (down & 2u) { if (s_feed_state == F_LOADING) { http_close(); s_feed_state = F_NONE; } s_screen = SCR_LIST; break; }
            if (s_feed_state == F_FAILED && (down & 1u)) { feed_load(s_feed_of); break; }
            if (s_feed_state == F_READY) {
                s_ep_cursor = (s_ep_cursor + step_y + s_feed.items) % s_feed.items;
                if (down & 5u) { play(s_ep_cursor, (down & 4u) != 0); s_screen = SCR_PLAYING; }
            }
            break;
        case SCR_PLAYING: {
            const int st = stream_state();
            if (down & 1u) {
                if (st == STREAM_PAUSED || st == STREAM_ENDED) stream_resume();
                else if (st != STREAM_IDLE) { stream_pause(); keep_place(); }
            }
            if (down & 4u) s_visual = (s_visual + 1) % VISUALS;
            /* the jumps, gathered while the stick is held, asked for once it is let go */
            if (step_x) s_pending += step_x > 0 ? JUMP_SHORT_ON : -JUMP_SHORT_BACK;
            if (step_y) s_pending += step_y > 0 ? -JUMP_LONG : JUMP_LONG;      /* (the stick down is a step down a list: back) */
            if (!dx && !dy && s_pending) { stream_seek(s_pending); s_pending = 0; }
            if (down & 2u) { leave_episode(); s_screen = SCR_EPISODES; }
            else if (st == STREAM_ENDED && s_ep >= 0) {
                static uint32_t ended_id;
                if (ended_id != s_ep_id) { ended_id = s_ep_id; keep_place(); }
            } else if (st == STREAM_PLAYING && (int32_t)(uvm2_now_us() - s_saved_us) > SAVE_EVERY_US) keep_place();
            break;
        }
        }

        feed_poll();
        stream_poll();
        if (s_screen == SCR_LIST) draw_list();
        else if (s_screen == SCR_EPISODES) draw_episodes();
        else draw_playing();
        s_frame++;

        uvm2_frame_end();
        axes = uvm2_cached_axes;        /* (the beam's core reads the console between its frames: soundtest.c) */
        buttons = uvm2_cached_buttons;
        uvm2_frame_begin();
        netmon_poll();
        stream_poll();                  /* (twice a frame: the jack is kept ahead even when the picture is slow) */
    }
}
