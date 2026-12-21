/* santa.c - where Santa is on Christmas Eve, on a globe drawn by the beam as curves.
 *
 * THE ROUTE: downloaded when the program starts, over the menu's WiFi (../netmon, the same way
 * ../radio plays), from the route file Google's Santa Tracker publishes (ROUTE_URL: ~420 stops,
 * each with its arrival, departure and presents delivered). It is kept on the card
 * (gamedata/santa/route.bin) for the next time without a network. Neither: our own list of a
 * hundred cities, one or more per time zone, each visited at its midnight (cities.h).
 *
 * THE TIME: the console has no clock. The answer to the route's download carries the date and
 * time (its Date header), and from then on the timer counts. Without it there is only the demo:
 * the whole night from takeoff, faster.
 *
 * THE PICTURE: the Earth seen from above Santa (orthographic), its coasts (coast.h, Natural
 * Earth's, public domain) and its edge as curves (uvmc2-sdk docs/curves.md), the sleigh, its trail
 * along the last stops and a ring on the next one.
 *
 * THE SOUND: music and effects made with ElevenLabs (tools/gen_audio.py), raw 16-bit mono at
 * AUDIO_HZ in the card's gamedata/santa/, mixed here and sent to the SDK's jack: on a PiTrex the
 * console's speaker, or a Bluetooth one the menu connected. Without the files, silence.
 *
 * The title screen first (button 1: the tracker, button 2: the demo), while the route downloads.
 *   button 1             the demo on / off (it starts at takeoff)
 *   button 2             the demo faster (x60, x300, x1200)
 *   button 3             the globe back over Santa
 *   button 4             the beam's time in the frame, in ms
 *   joystick             turn the globe
 *   all four held        back to the menu (the SDK)
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "uvm2_bus.h"
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "uvm2_jack.h"
#ifdef SANTA_WEB
/* the web's build (make web, src/web/santa_web.c): no PiTrex network. Google's route cannot be
 * fetched from a browser (its server sends no CORS header), so the web flies the built-in route,
 * on the browser's clock */
#define netlog(...) ((void)0)
#define netmon_poll() ((void)0)
int64_t santa_web_unix_time(void);
#else
#include "netmon_client.h"
#include "http.h"
#endif
#include "coast.h"
#include "cities.h"

uint32_t uvm2_now_us(void);
extern volatile uint8_t  uvm2_cached_buttons;       /* active low, J1 in bits 0-3 */
extern volatile uint32_t uvm2_cached_axes;          /* J1X << 24 | J1Y << 16 */

#define ROUTE_URL "https://firebasestorage.googleapis.com/v0/b/santa-tracker-firebase.appspot.com/o/route%2Fsanta_en.json?alt=media"
#define CACHE_PATH "santa/route.bin"
#define CACHE_MAGIC 0x31544E53u                     /* "SNT1" */
#define DEG 0.017453293f

enum { MAX_STOPS = 640, NAME_MAX = 32, JSON_MAX = 3 << 20,
       GX = 0, GY = 2, RADIUS = 96,                 /* the globe on the screen, device units: between the text above and below */
       RUN_MAX = 240,                               /* points of one coast's curve (a spline takes 257) */
       STICK = 40, TRAIL_STOPS = 4, SPIN_MAX = 70,
       FETCH_TRIES = 5, RETRY_US = 30000000, STALL_US = 20000000 };

/* ── the route ── times in seconds from 00:00 UTC on the 24th of December */
struct stop { int32_t arr, dep; float lat, lng; double presents; char city[NAME_MAX], region[NAME_MAX]; };
static struct stop s_stop[MAX_STOPS];
static int s_stops;
static const char *s_source = "";

/* ── dates: days since 1970-01-01 (Howard Hinnant's days_from_civil) ── */
static int64_t days_from_civil(int y, int m, int d)
{
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int yoe = (int)(y - era * 400);
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}
static void civil_from_days(int64_t z, int *y, int *m, int *d)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int doe = (int)(z - era * 146097);
    const int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int mp = (5 * doy + 2) / 153;
    *d = doy - (153 * mp + 2) / 5 + 1;
    *m = mp + (mp < 10 ? 3 : -9);
    *y = (int)(yoe + era * 400) + (*m <= 2);
}

/* "Mon, 21 Dec 2026 19:30:00 GMT" -> seconds since 1970, or 0 */
static int64_t parse_http_date(const char *s)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *p = strchr(s, ',');
    if (!p) return 0;
    char *e;
    const long day = strtol(p + 1, &e, 10);
    while (*e == ' ') e++;
    int mon = 0;
    for (int i = 0; i < 12; i++) if (!strncmp(e, months + i * 3, 3)) mon = i + 1;
    if (!mon) return 0;
    const long year = strtol(e + 3, &e, 10);
    const long hh = strtol(e, &e, 10);
    if (*e != ':') return 0;
    const long mm = strtol(e + 1, &e, 10);
    if (*e != ':') return 0;
    const long ss = strtol(e + 1, &e, 10);
    if (year < 2000 || day < 1 || day > 31) return 0;
    return days_from_civil((int)year, mon, (int)day) * 86400 + hh * 3600 + mm * 60 + ss;
}

/* ── the route from Google's JSON ── */
static const char *jp, *je;
static char jc(void) { return jp < je ? *jp : 0; }
static void jws(void) { while (jp < je && (*jp == ' ' || *jp == '\n' || *jp == '\r' || *jp == '\t')) jp++; }

/* a letter of Latin-1 as the font's capitals (it has no accents) */
static char fold(unsigned cp)
{
    static const char latin1[] = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTSAAAAAAACEEEEIIIIDNOOOOO/OUUUUYTY";
    if (cp < 128) return (char)cp;
    if (cp >= 0xC0 && cp <= 0xFF) return latin1[cp - 0xC0];
    return '?';
}
/* a string into out (max with its 0), or skipped when out is 0 */
static int jstr(char *out, int max)
{
    int o = 0;
    if (jc() != '"') return 0;
    jp++;
    while (jp < je && *jp != '"') {
        unsigned cp = (unsigned char)*jp++;
        if (cp == '\\' && jp < je) {
            const char esc = *jp++;
            cp = (unsigned char)esc;
            if (esc == 'n' || esc == 't' || esc == 'r') cp = ' ';
            else if (esc == 'u') {
                cp = 0;
                for (int i = 0; i < 4 && jp < je; i++) {
                    const char h = *jp++;
                    cp = cp * 16 + (unsigned)(h >= 'a' ? h - 'a' + 10 : h >= 'A' ? h - 'A' + 10 : h - '0');
                }
            }
        } else if (cp >= 0x80) {                    /* UTF-8 */
            const int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
            cp &= more == 3 ? 0x07u : more == 2 ? 0x0Fu : 0x1Fu;
            for (int i = 0; i < more && jp < je; i++) cp = cp << 6 | ((unsigned char)*jp++ & 0x3Fu);
        }
        if (out && o < max - 1) out[o++] = fold(cp);
    }
    if (jp < je) jp++;
    if (out) out[o] = 0;
    return 1;
}
static double jnum(void)
{
    char *e;
    const double v = strtod(jp, &e);
    jp = e > jp ? e : jp + 1;
    return v;
}
static void jskip(void)
{
    jws();
    const char c = jc();
    if (c == '"') { jstr(0, 0); return; }
    if (c == '{' || c == '[') {
        int depth = 0;
        while (jp < je) {
            const char k = *jp;
            if (k == '"') { jstr(0, 0); continue; }
            jp++;
            if (k == '{' || k == '[') depth++;
            else if ((k == '}' || k == ']') && --depth == 0) return;
        }
        return;
    }
    while (jp < je && *jp != ',' && *jp != '}' && *jp != ']') jp++;     /* a number, true, false, null */
}
/* an object's members, one call of member() each, the value at jp */
static int jobject(void (*member)(const char *key, void *ctx), void *ctx)
{
    char key[40];
    jws();
    if (jc() != '{') { jskip(); return 0; }
    jp++;
    for (;;) {
        jws();
        if (jc() == '}') { jp++; return 1; }
        if (!jstr(key, sizeof key)) return 0;
        jws();
        if (jc() != ':') return 0;
        jp++;
        jws();
        const char *at = jp;
        member(key, ctx);
        if (jp == at) jskip();
        jws();
        if (jc() == ',') jp++;
        if (jp >= je) return 0;
    }
}
struct raw_stop { double arr, dep, presents, lat, lng; char city[NAME_MAX], region[NAME_MAX]; };
static void location_member(const char *key, void *ctx)
{
    struct raw_stop *r = ctx;
    if (!strcmp(key, "lat")) r->lat = jnum();
    else if (!strcmp(key, "lng")) r->lng = jnum();
}
static void stop_member(const char *key, void *ctx)
{
    struct raw_stop *r = ctx;
    if (!strcmp(key, "arrival")) r->arr = jnum();
    else if (!strcmp(key, "departure")) r->dep = jnum();
    else if (!strcmp(key, "presentsDelivered")) r->presents = jnum();
    else if (!strcmp(key, "city")) jstr(r->city, NAME_MAX);
    else if (!strcmp(key, "region")) jstr(r->region, NAME_MAX);
    else if (!strcmp(key, "location")) jobject(location_member, r);
}
static int64_t s_parse_day0;                        /* the route's 24th of December, seconds since 1970 */
static void root_member(const char *key, void *ctx)
{
    (void)ctx;
    if (strcmp(key, "destinations")) return;
    if (jc() != '[') return;
    jp++;
    s_stops = 0;
    for (;;) {
        jws();
        if (jc() == ']') { jp++; return; }
        struct raw_stop r;
        memset(&r, 0, sizeof r);
        if (!jobject(stop_member, &r)) return;
        if (s_stops < MAX_STOPS && r.arr > 0) {
            const int64_t arr = (int64_t)(r.arr / 1000.0), dep = (int64_t)(r.dep / 1000.0);
            if (!s_stops) s_parse_day0 = arr / 86400 * 86400;
            struct stop *s = &s_stop[s_stops++];
            s->arr = (int32_t)(arr - s_parse_day0);
            s->dep = (int32_t)((dep > arr ? dep : arr) - s_parse_day0);
            s->lat = (float)r.lat; s->lng = (float)r.lng; s->presents = r.presents;
            memcpy(s->city, r.city, NAME_MAX); memcpy(s->region, r.region, NAME_MAX);
        }
        jws();
        if (jc() == ',') jp++;
        if (jp >= je) return;
    }
}
static int parse_route(const char *json, int n)
{
    jp = json; je = json + n;
    s_stops = 0;
    jobject(root_member, 0);
    return s_stops >= 2;
}

/* ── the route on the card ── */
static unsigned char s_json[JSON_MAX];
static void save_route(void)
{
    const uint32_t head[2] = { CACHE_MAGIC, (uint32_t)s_stops };
    const uint32_t n = (uint32_t)(sizeof head + s_stops * sizeof s_stop[0]);
    memcpy(s_json, head, sizeof head);              /* (the JSON is read: its buffer takes the file) */
    memcpy(s_json + sizeof head, s_stop, s_stops * sizeof s_stop[0]);
    if (!uvm2_sd_write(CACHE_PATH, s_json, n))
        netlog("santa: the route could not be saved");
}
static int load_route(void)
{
    const uint32_t n = uvm2_sd_read(CACHE_PATH, s_json, sizeof s_json);
    uint32_t head[2];
    if (n < sizeof head) return 0;
    memcpy(head, s_json, sizeof head);
    if (head[0] != CACHE_MAGIC || head[1] < 2 || head[1] > MAX_STOPS ||
        n != sizeof head + head[1] * sizeof s_stop[0]) return 0;
    s_stops = (int)head[1];
    memcpy(s_stop, s_json + sizeof head, s_stops * sizeof s_stop[0]);
    return 1;
}

/* ── our own route: every city at its midnight, the North Pole before and after ── */
static void builtin_route(void)
{
    double pop = 0;
    for (int i = 0; i < CITY_COUNT; i++) pop += CITIES[i].pop_k;
    const double per_k = 7.9e9 / pop;               /* presents per thousand people: the world's */
    s_stops = 0;
    struct stop *pole = &s_stop[s_stops++];
    memset(pole, 0, sizeof *pole);
    snprintf(pole->city, NAME_MAX, "SANTA'S VILLAGE"); snprintf(pole->region, NAME_MAX, "NORTH POLE");
    pole->lat = 84.6f; pole->lng = 168.0f;
    for (int i = 0; i < CITY_COUNT; i++) {
        /* (the cities of one zone one after another, east to west as the list has them, within 14
         *  minutes: zones are as little as 15 apart, Nepal's +5:45 between +5:30 and +6) */
        int same = 0, at = 0;
        for (int k = 0; k < CITY_COUNT; k++) if (CITIES[k].utc_min == CITIES[i].utc_min) { if (k < i) at++; same++; }
        struct stop *s = &s_stop[s_stops++];
        s->arr = 86400 - CITIES[i].utc_min * 60 + at * 840 / same;
        s->dep = s->arr + 60;
        s->lat = CITIES[i].lat; s->lng = CITIES[i].lng;
        s->presents = CITIES[i].pop_k * per_k;      /* (this stop's own, summed below) */
        snprintf(s->city, NAME_MAX, "%s", CITIES[i].name);
        snprintf(s->region, NAME_MAX, "%s", CITIES[i].region);
    }
    /* sorted by arrival (zones of half an hour fall between the others) */
    for (int i = 2; i < s_stops; i++)
        for (int k = i; k > 1 && s_stop[k].arr < s_stop[k - 1].arr; k--) {
            struct stop t = s_stop[k]; s_stop[k] = s_stop[k - 1]; s_stop[k - 1] = t;
        }
    double presents = 0;
    for (int i = 1; i < s_stops; i++) { presents += s_stop[i].presents; s_stop[i].presents = presents; }
    pole->arr = pole->dep = s_stop[1].arr - 600;
    struct stop *home = &s_stop[s_stops++];
    *home = *pole;
    home->arr = home->dep = s_stop[s_stops - 2].dep + 3600;
    home->presents = presents;
}

/* ── the clock ── */
static int     s_have_time;                         /* the network told the time */
static int64_t s_unix_sync;                         /* seconds since 1970 when it did ... */
static uint64_t s_us_since_sync;                    /* ... and microseconds counted since */
static uint32_t s_last_us;
static int64_t s_day0;                              /* this Christmas Eve's 00:00 UTC, seconds since 1970 */
static int     s_demo = 1, s_speed_i;
static double  s_demo_t;
static const int SPEEDS[] = { 1, 60, 300, 1200 };     /* (the demo starts at x1: the night as it will be) */

static void set_season(int64_t unix_now)
{
    int y, m, d;
    civil_from_days(unix_now / 86400, &y, &m, &d);
    if (m == 1) y--;                                /* (January: still last Christmas's) */
    s_day0 = days_from_civil(y, 12, 24) * 86400;
}
static double now_t(void)                           /* seconds from 00:00 UTC on the 24th */
{
    if (s_demo || !s_have_time) return s_demo_t;
    return (double)(s_unix_sync - s_day0) + (double)s_us_since_sync / 1e6;
}
static void demo_start(void) { s_demo_t = s_stop[0].dep - 5; }

/* ── the settings: the units and the demo's speed, kept on the card (config/, where a PiTrex keeps
 * every setting: uvm2_sd_pitrex.c) as one line of text ── */
#define SETTINGS_PATH "config/santa.cfg"
static int s_miles;
static void settings_load(void)
{
    char t[64] = { 0 };
    if (!uvm2_sd_read(SETTINGS_PATH, (unsigned char *)t, sizeof t - 1)) return;
    const char *u = strstr(t, "units="), *v = strstr(t, "speed=");
    if (u) s_miles = strncmp(u + 6, "mi", 2) == 0;
    if (v) {
        const int x = atoi(v + 6);
        for (int i = 0; i < (int)(sizeof SPEEDS / sizeof SPEEDS[0]); i++) if (SPEEDS[i] == x) s_speed_i = i;
    }
}
static void settings_save(void)
{
    char t[64];
    const int n = snprintf(t, sizeof t, "units=%s\nspeed=%d\n", s_miles ? "mi" : "km", SPEEDS[s_speed_i]);
    if (!uvm2_sd_write(SETTINGS_PATH, (const unsigned char *)t, (uint32_t)n)) netlog("santa: the settings could not be saved");
}

/* ── the download ── */
enum { NET_WAIT, NET_FETCH, NET_DONE, NET_FAILED, NET_OFF };
static int s_net, s_tries, s_got;
static uint32_t s_retry_at;
static char s_net_msg[48];

#ifndef SANTA_WEB
static void fetch_start(void)
{
    const struct http_request r = { ROUTE_URL, 0, 0 };
    s_got = 0;
    s_tries++;
    netlog("santa: the route, try %d", s_tries);
    if (!http_get(&r)) { snprintf(s_net_msg, sizeof s_net_msg, "%s", http_message()); s_net = NET_FAILED;
                         s_retry_at = uvm2_now_us() + RETRY_US; return; }
    s_net = NET_FETCH;
    snprintf(s_net_msg, sizeof s_net_msg, "LOADING THE ROUTE");
}
static void fetch_failed(const char *why)
{
    http_close();
    snprintf(s_net_msg, sizeof s_net_msg, "%s", why);
    netlog("santa: %s", why);
    s_net = NET_FAILED;
    s_retry_at = uvm2_now_us() + RETRY_US;
}
#endif
#ifdef SANTA_WEB
static void net_poll(void)
{
    if (s_net == NET_DONE) return;
    s_unix_sync = santa_web_unix_time(); s_us_since_sync = 0; s_have_time = 1;
    set_season(s_unix_sync);
    s_demo = 0;
    s_net = NET_DONE;
    s_net_msg[0] = 0;
}
#else
static void net_poll(void)
{
    const struct netmon_table *t = NETMON;
    if (s_net == NET_DONE || s_net == NET_OFF) return;
    if (t->magic != NETMON_MAGIC) { s_net = NET_OFF; snprintf(s_net_msg, sizeof s_net_msg, "NO WIFI"); return; }
    if (s_net == NET_WAIT || s_net == NET_FAILED) {
        if (t->state != NETMON_UP) {
            if (s_net == NET_WAIT) snprintf(s_net_msg, sizeof s_net_msg, t->state == NETMON_STARTING ? "JOINING THE WIFI" :
                                         "NO WIFI: MENU SETTINGS > WIFI");
            return;
        }
        if (s_net == NET_FAILED && (s_tries >= FETCH_TRIES || (int32_t)(uvm2_now_us() - s_retry_at) < 0)) return;
        fetch_start();
        return;
    }
    const int st = http_poll();
    if (st == HTTP_FAILED) { fetch_failed(http_message()); return; }
    if (st < HTTP_BODY) return;
    if (!s_have_time) {                             /* the time, from the answer's headers */
        char date[48];
        if (http_header_copy("date", date, sizeof date)) {
            const int64_t u = parse_http_date(date);
            if (u) {
                s_unix_sync = u; s_us_since_sync = 0; s_have_time = 1;
                set_season(u);
                s_demo = 0;
                netlog("santa: the time is %s", date);
            }
        }
    }
    if (http_status() != 200) { char m[48]; snprintf(m, sizeof m, "THE ROUTE: HTTP %d", http_status()); fetch_failed(m); return; }
    for (int rounds = 0; rounds < 64; rounds++) {   /* (256 KB a frame at most: the picture goes on) */
        if (s_got >= JSON_MAX) { fetch_failed("THE ROUTE IS TOO BIG"); return; }
        const int n = http_read(s_json + s_got, JSON_MAX - s_got < 4096 ? JSON_MAX - s_got : 4096);
        if (n <= 0) break;
        s_got += n;
    }
    const uint32_t total = http_total();
    if (total) snprintf(s_net_msg, sizeof s_net_msg, "LOADING THE ROUTE %d%%", (int)((uint64_t)s_got * 100 / total));
    if (st != HTTP_DONE || http_available() > 0) {
        if ((int32_t)(uvm2_now_us() - http_last_byte_us()) > STALL_US) fetch_failed("THE ROUTE STOPPED COMING");
        return;
    }
    http_close();
    if (!parse_route((const char *)s_json, s_got)) {
        if (!load_route()) builtin_route();         /* (the parse spoiled the stops) */
        fetch_failed("THE ROUTE DID NOT READ");
        s_tries = FETCH_TRIES;
        return;
    }
    netlog("santa: %d stops from %d bytes", s_stops, s_got);
    s_source = "GOOGLE SANTA TRACKER";
    s_net = NET_DONE;
    s_net_msg[0] = 0;
    save_route();
    if (s_demo) demo_start();
}
#endif

/* ── the sound ── */
#define AUDIO_HZ 16000
enum { SND_MUSIC_TITLE, SND_MUSIC_FLIGHT, SND_BELLS, SND_TAKEOFF, SND_START, SOUNDS,
       AUDIO_MAX = 6 << 20 };                       /* samples of all of them together (192 s) */
static const char *const SOUND_FILE[SOUNDS] = { "santa/MUSIC_TITLE.RAW", "santa/MUSIC_FLIGHT.RAW",
    "santa/SFX_BELLS.RAW", "santa/SFX_TAKEOFF.RAW", "santa/SFX_START.RAW" };
static int16_t s_audio[AUDIO_MAX];
static const int16_t *s_snd[SOUNDS];
static uint32_t s_snd_n[SOUNDS];
static int s_jack, s_music = -1, s_sfx = -1;
static uint32_t s_music_at, s_sfx_at;               /* in AUDIO_HZ samples */
static int s_half;                                  /* the jack runs at twice AUDIO_HZ: which half */

static void audio_load(void)
{
    uint32_t used = 0;
    for (int i = 0; i < SOUNDS; i++) {
        const uint32_t n = uvm2_sd_read(SOUND_FILE[i], (unsigned char *)(s_audio + used), (AUDIO_MAX - used) * 2u) / 2u;
        s_snd[i] = n ? s_audio + used : 0;
        s_snd_n[i] = n;
        used += n;
        netlog("santa: %s, %lu samples", SOUND_FILE[i], (unsigned long)n);
    }
    s_jack = uvm2_jack_init();
}
static void music(int k) { if (k != s_music) { s_music = k; s_music_at = 0; } }
static void sfx(int k, int over) { if (s_sfx < 0 || over) { s_sfx = k; s_sfx_at = 0; } }
static int sample_of(int k, uint32_t at) { return k >= 0 && s_snd[k] && at < s_snd_n[k] ? s_snd[k][at] : 0; }
static void audio_frame(void)
{
    if (!s_jack) return;
    int16_t out[256];
    for (int room = uvm2_jack_space(); room > 0; ) {
        const int n = room < 256 ? room : 256;
        for (int i = 0; i < n; i++) {
            /* (each AUDIO_HZ sample twice, the second halfway to the next one) */
            int m = sample_of(s_music, s_music_at), e = sample_of(s_sfx, s_sfx_at);
            if (s_half) {
                m = (m + sample_of(s_music, s_music_at + 1 < s_snd_n[s_music < 0 ? 0 : s_music] ? s_music_at + 1 : 0)) / 2;
                e = (e + sample_of(s_sfx, s_sfx_at + 1)) / 2;
            }
            int v = m * 5 / 8 + e;                  /* (the music under the effects) */
            out[i] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
            if ((s_half ^= 1) == 0) {
                if (s_music >= 0 && ++s_music_at >= s_snd_n[s_music]) s_music_at = 0;      /* (a loop) */
                if (s_sfx >= 0 && ++s_sfx_at >= s_snd_n[s_sfx]) s_sfx = -1;
            }
        }
        uvm2_jack_write(out, n);
        room -= n;
    }
}

/* ── where Santa is ── */
struct where {
    int at;                 /* the stop he is at or flying to */
    int flying;
    float lat, lng;         /* now */
    double presents;
};
static float wrap180(float a) { while (a > 180.f) a -= 360.f; while (a < -180.f) a += 360.f; return a; }

/* the point a fraction f along the great circle from a to b */
static void slerp(float la1, float lo1, float la2, float lo2, float f, float *la, float *lo)
{
    const float a1 = la1 * DEG, b1 = lo1 * DEG, a2 = la2 * DEG, b2 = lo2 * DEG;
    const float x1 = uvm2_fcos(a1) * uvm2_fcos(b1), y1 = uvm2_fcos(a1) * uvm2_fsin(b1), z1 = uvm2_fsin(a1);
    const float x2 = uvm2_fcos(a2) * uvm2_fcos(b2), y2 = uvm2_fcos(a2) * uvm2_fsin(b2), z2 = uvm2_fsin(a2);
    const float x = x1 + (x2 - x1) * f, y = y1 + (y2 - y1) * f, z = z1 + (z2 - z1) * f;     /* (the chord, then back onto the sphere) */
    if (x * x + y * y + z * z < 1e-6f) { *la = la1; *lo = lo1; return; }
    *la = uvm2_fatan2(z, sqrtf(x * x + y * y)) / DEG;
    *lo = uvm2_fatan2(y, x) / DEG;
}
static void where_now(double t, struct where *w)
{
    int i = 0;
    while (i + 1 < s_stops && s_stop[i + 1].arr <= t) i++;
    const struct stop *a = &s_stop[i];
    w->at = i; w->flying = 0;
    w->lat = a->lat; w->lng = a->lng; w->presents = a->presents;
    if (t < a->dep || i + 1 >= s_stops) {
        /* at a stop the presents are delivered, from the last stop's count to this one's over
         * his time there; in the air the count holds (no presents fall into the sea) */
        if (i == 0) w->presents = 0;
        else if (t < a->dep && a->dep > a->arr)
            w->presents = s_stop[i - 1].presents + (a->presents - s_stop[i - 1].presents) * ((t - a->arr) / (double)(a->dep - a->arr));
        return;
    }
    const struct stop *b = &s_stop[i + 1];
    float f = (float)((t - a->dep) / (double)(b->arr - a->dep > 0 ? b->arr - a->dep : 1));
    if (f < 0.f) f = 0.f;
    if (f > 1.f) f = 1.f;
    w->at = i + 1; w->flying = 1;
    slerp(a->lat, a->lng, b->lat, b->lng, f, &w->lat, &w->lng);
    w->presents = a->presents;
}

/* ── the globe ── */
static float s_view_lat = 50.f, s_view_lng = 168.f, s_spin_lat, s_spin_lng;
static float s_sp, s_cp;

static void view_set(float lat, float lng)
{
    s_sp = uvm2_fsin(lat * DEG); s_cp = uvm2_fcos(lat * DEG);
    s_view_lat = lat; s_view_lng = lng;
}
/* the screen point of (lat, lng); z < 0 behind the globe */
static void project(float lat, float lng, float *x, float *y, float *z)
{
    const float la = lat * DEG, dl = (lng - s_view_lng) * DEG;
    const float cl = uvm2_fcos(la), sl = uvm2_fsin(la), cd = uvm2_fcos(dl), sd = uvm2_fsin(dl);
    *x = GX + RADIUS * cl * sd;
    *y = GY + RADIUS * (s_cp * sl - s_sp * cl * cd);
    *z = s_sp * sl + s_cp * cl * cd;
}

/* a curve gathered point by point, cut where it goes behind the globe */
static float s_rx[RUN_MAX + 1], s_ry[RUN_MAX + 1];
static int s_rn;
static float s_rlen;
static void run_flush(void)
{
    if (s_rn >= 2 && s_rlen >= 5.f) uvm2_draw_spline(s_rx, s_ry, s_rn);
    s_rn = 0; s_rlen = 0.f;
}
static void run_add(float x, float y)
{
    if (s_rn) {
        const float dx = x - s_rx[s_rn - 1], dy = y - s_ry[s_rn - 1];
        const float d2 = dx * dx + dy * dy;
        if (d2 < 0.5f) return;                      /* (the same point twice would be a corner) */
        s_rlen += sqrtf(d2);
    }
    s_rx[s_rn] = x; s_ry[s_rn] = y; s_rn++;
    if (s_rn == RUN_MAX) {                          /* full: on in a new curve from this point */
        run_flush();
        s_rx[0] = x; s_ry[0] = y; s_rn = 1;
    }
}
/* a path on the sphere through (lat, lng) points, each leg in steps of at most STEP degrees */
struct sphere_path { float plat, plng, pz; int any; float step; };
static void path_begin(struct sphere_path *p, float step) { p->any = 0; p->step = step; s_rn = 0; s_rlen = 0.f; }
static void path_point(struct sphere_path *p, float lat, float lng)
{
    float x, y, z;
    if (!p->any) {
        project(lat, lng, &x, &y, &z);
        if (z >= 0.f) run_add(x, y);
        p->plat = lat; p->plng = lng; p->pz = z; p->any = 1;
        return;
    }
    const float dlat = lat - p->plat, dlng = wrap180(lng - p->plng);
    const float alat = dlat < 0 ? -dlat : dlat, alng = dlng < 0 ? -dlng : dlng;
    const int steps = (int)((alat > alng ? alat : alng) / p->step) + 1;
    for (int k = 1; k <= steps; k++) {
        const float f = (float)k / steps;
        project(p->plat + dlat * f, p->plng + dlng * f, &x, &y, &z);
        if ((z >= 0.f) != (p->pz >= 0.f)) {         /* over the edge: where it crosses */
            const float c = f - (1.f - p->pz / (p->pz - z)) / steps;
            float cx, cy, cz;
            project(p->plat + dlat * c, p->plng + dlng * c, &cx, &cy, &cz);
            run_add(cx, cy);
            if (z < 0.f) run_flush();
        }
        if (z >= 0.f) run_add(x, y);
        p->pz = z;
    }
    p->plat = lat; p->plng = lng;
}

static void draw_coasts(void)
{
    struct sphere_path p;
    uvm2_draw_intensity(0x4C);
    for (int c = 0; c < COAST_LINES; c++) {
        path_begin(&p, 6.f);
        for (int k = COAST_START[c]; k < COAST_START[c + 1]; k++)
            path_point(&p, COAST_PTS[k][0] * 0.01f, COAST_PTS[k][1] * 0.01f);
        run_flush();
    }
}

struct ring { float x, y, r; };
static void ring_at(void *ctx, float t, float *x, float *y)
{
    const struct ring *k = ctx;
    *x = k->x + k->r * uvm2_fcos(t);
    *y = k->y + k->r * uvm2_fsin(t);
}
static void ring(float x, float y, float r, int bright)
{
    struct ring k = { x, y, r };
    uvm2_draw_intensity(bright);
    uvm2_bz_begin();
    uvm2_bz_fn(ring_at, &k, 3.14159265f, 3.14159265f + 6.2831853f, 4);     /* (from its left side: one bright dot less) */
    uvm2_bz_draw();
}

/* the sleigh, facing right: its body and its runner, beziers (A C C A ...) */
static const float SLEIGH_BODY[][2] = { { -6, 6 }, { -6, 3 }, { -6, 0 }, { -5, -1 }, { -2, -1 }, { 2, -1 }, { 4, -1 },
                                        { 6, -1 }, { 7, 1 }, { 7, 4 } };
static const float SLEIGH_RUNNER[][2] = { { -7, -2 }, { -8, -3 }, { -7, -4 }, { -5, -4 }, { -1, -4 }, { 4, -4 }, { 7, -4 },
                                          { 9, -4 }, { 10, -2 }, { 8, -1 } };
static void sleigh_part(const float (*p)[2], int n, float x, float y, float sx, float sy)
{
    float bx[22], by[22];
    for (int i = 0; i < n; i++) {
        bx[i] = x + p[i][0] * sx; by[i] = y + p[i][1] * sy;
        if (bx[i] < -126.f || bx[i] > 126.f || by[i] < -126.f || by[i] > 126.f) return;   /* (a part off the screen is left out) */
    }
    uvm2_draw_bezier(bx, by, n);
}
/* Santa in it, sitting at the back: his coat, his arm on the reins, his head and his cap */
static const float SANTA_COAT[][2] = { { -5, 5 }, { -5.5f, 7.5f }, { -4.5f, 9.5f }, { -2, 9.5f }, { 0.5f, 9.5f }, { 2, 7.5f },
                                       { 2, 5 } };
static const float SANTA_ARM[][2] = { { 0, 8 }, { 2, 7.5f }, { 3.5f, 6.5f }, { 5.5f, 6.5f } };
static const float SANTA_HEAD[][2] = { { -2, 9.5f }, { -3.4f, 9.5f }, { -4, 10.6f }, { -4, 11.5f }, { -4, 12.6f },
                                       { -3.1f, 13.5f }, { -2, 13.5f }, { -0.9f, 13.5f }, { 0, 12.6f }, { 0, 11.5f },
                                       { 0, 10.6f }, { -0.6f, 9.5f }, { -2, 9.5f } };
static const float SANTA_CAP[][2] = { { -4, 12.5f }, { -4, 15 }, { -5.5f, 16 }, { -7, 15 }, { -4, 18 }, { 0, 16 },
                                      { 0, 12.5f } };
/* a reindeer, facing right, its chest at (0, 0): back, neck, head and belly in one stroke, an
 * antler, and its legs, which gallop */
static const float DEER_BODY[][2] = { { -9, 2 }, { -7, 3.5f }, { -2, 3.5f }, { 1, 3 }, { 2, 4.5f }, { 2.5f, 6 },
                                      { 3.5f, 7 }, { 4.5f, 7.5f }, { 6, 7 }, { 7.5f, 6 }, { 7, 5 }, { 5, 5 },
                                      { 3.5f, 5.5f }, { 2.5f, 4 }, { 2, 1.5f }, { 1, 0 }, { -2, -1 }, { -6, -1 },
                                      { -9, 0 }, { -10, 0.5f }, { -10, 1.5f }, { -9, 2 } };
static const float DEER_ANTLER[][2] = { { 1, 11.5f }, { 2.5f, 10.5f }, { 3.2f, 9 }, { 3.8f, 7.2f }, { 4.4f, 9 }, { 5, 10.5f },
                                        { 6.5f, 11.5f } };
static uint32_t s_tick;                             /* (frames, for the gallop) */
static void reindeer(float x, float y, float sx, float sy, float phase)
{
    const float g = uvm2_fsin(s_tick * 0.35f + phase), lift = 1.f + 0.6f * g;
    y += lift * sy;
    sleigh_part(DEER_BODY, 22, x, y, sx, sy);
    sleigh_part(DEER_ANTLER, 7, x, y, sx, sy);
    /* the legs, as a V at each end: front ones reach forward when the hind ones reach back */
    const float r = 3.f * g;
    const float FRONT[][2] = { { 1 + r, -5 }, { 1 + r * 0.6f, -3.2f }, { 0.5f, -1.8f }, { 0.5f, -0.5f },
                               { 0.f, -1.8f }, { -1 - r * 0.6f, -3.2f }, { -1 - r, -5 } };
    const float HIND[][2] = { { -7 - r, -5 }, { -7 - r * 0.6f, -3.2f }, { -7.5f, -2 }, { -7.5f, -1 },
                              { -8, -2 }, { -9 + r * 0.6f, -3.2f }, { -9 + r, -5 } };
    sleigh_part(FRONT, 7, x, y, sx, sy);
    sleigh_part(HIND, 7, x, y, sx, sy);
}
/* the team: n reindeer ahead of the sleigh, and the reins from Santa's hands */
static void team(float x, float y, float sx, float size, int n)
{
    for (int i = 0; i < n; i++) {
        const float dx = 22.f + 16.f * i;
        uvm2_draw_intensity(0x70);
        reindeer(x + dx * sx, y + 1.f * size, sx, size, i * 1.3f);
    }
    if (n) {
        const float rx[3] = { x + 5.5f * sx, x + 14.f * sx, x + 22.f * sx };
        const float ry[3] = { y + 6.5f * size, y + 5.5f * size, y + (4.f + 1.f) * size };
        int ok = 1;
        for (int i = 0; i < 3; i++) if (rx[i] < -126.f || rx[i] > 126.f) ok = 0;
        uvm2_draw_intensity(0x48);
        if (ok) uvm2_draw_spline(rx, ry, 3);
    }
}
static void sleigh_team(float x, float y, int left, float size, int deer);
static void sleigh_at(float x, float y, int left, float size)
{
    sleigh_team(x, y, left, size, 0);
}
static void sleigh_team(float x, float y, int left, float size, int deer)
{
    const float sx = left ? -size : size;
    team(x, y + 2.f, sx, size, deer);
    uvm2_draw_intensity(0x7F);
    sleigh_part(SANTA_COAT, 7, x, y + 2.f, sx, size);
    sleigh_part(SANTA_ARM, 4, x, y + 2.f, sx, size);
    sleigh_part(SANTA_HEAD, 13, x, y + 2.f, sx, size);
    sleigh_part(SANTA_CAP, 7, x, y + 2.f, sx, size);
    sleigh_part(SLEIGH_BODY, 10, x, y + 2.f, sx, size);
    sleigh_part(SLEIGH_RUNNER, 10, x, y + 2.f, sx, size);
}
static void sleigh(float x, float y, int left) { sleigh_team(x, y, left, 1.4f, 1); }

/* the distance along the Earth between two places (haversine, the Earth a sphere of 6371 km) */
static double great_circle_km(double lat1, double lng1, double lat2, double lng2)
{
    const double d = 3.14159265358979 / 180.0;
    const double a = sin((lat2 - lat1) * d / 2), b = sin((lng2 - lng1) * d / 2);
    const double h = a * a + cos(lat1 * d) * cos(lat2 * d) * b * b;
    return 2.0 * 6371.0 * asin(sqrt(h < 1.0 ? h : 1.0));
}

/* the last stops and Santa's place, along the great circles */
static void draw_trail(const struct where *w)
{
    struct sphere_path p;
    const int last = w->flying ? w->at - 1 : w->at;     /* the last stop reached */
    int first = last - (TRAIL_STOPS - 1);
    if (first < 0) first = 0;
    path_begin(&p, 3.f);
    uvm2_draw_intensity(0x38);
    for (int i = first; i <= last; i++) path_point(&p, s_stop[i].lat, s_stop[i].lng);
    if (w->flying) path_point(&p, w->lat, w->lng);
    run_flush();
}

/* ── text ── */
static void text_centred(int y, const char *s, int scale, int bright)
{
    char t[64];                                     /* (the font's capitals) */
    size_t n = 0;
    for (; s[n] && n < sizeof t - 1; n++) t[n] = s[n] >= 'a' && s[n] <= 'z' ? (char)(s[n] - 'a' + 'A') : s[n];
    t[n] = 0;
    while (scale > 1 && (int)n * ((7 * scale) >> 1) > 250) scale--;     /* (a long name, smaller) */
    const int w = (int)n * ((7 * scale) >> 1);
    /* chained: no re-zero between letters. Text costs per stroke, ~0.23 ms a letter re-zeroed
     * on a Zero 2, and about 40% less chained (uvm2_hud.c measured it the same) */
    uvm2_print_text_chained(-w / 2, y, t, scale, bright);
}
static void with_commas(char *out, size_t max, double v)
{
    char d[32];
    snprintf(d, sizeof d, "%.0f", v < 0 ? 0 : v);
    const int n = (int)strlen(d);
    size_t o = 0;
    for (int i = 0; i < n && o + 2 < max; i++) {
        if (i && (n - i) % 3 == 0) out[o++] = ',';
        out[o++] = d[i];
    }
    out[o] = 0;
}
static void hms(char *out, size_t max, double secs)
{
    if (secs < 0) secs = 0;
    const long s = (long)secs;
    if (s >= 86400) snprintf(out, max, "%ldD %02ld:%02ld:%02ld", s / 86400, s / 3600 % 24, s / 60 % 60, s % 60);
    else if (s >= 3600) snprintf(out, max, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    else snprintf(out, max, "%02ld:%02ld", s / 60, s % 60);
}

static int s_show_beam;
static uint32_t s_beam_cycles;
static uint32_t s_say_demo_until;                   /* the demo's line is shown a few seconds, not always */
static int s_last_at = -1, s_was_before = 1;
/* the list's cycles after each part of the picture (the edge, the coasts, Santa's, the text): read
 * over WiFi with wifimem.py, santa_cycles[0..3] */
volatile uint32_t santa_cycles[4];

static void draw(void)
{
    const double t = now_t();
    struct where w;
    where_now(t, &w);
    const int before = t < s_stop[0].dep, after = t >= s_stop[s_stops - 1].arr;
    if (s_was_before && !before && !after) sfx(SND_TAKEOFF, 1);
    else if (!w.flying && w.at != s_last_at && s_last_at >= 0 && !before) sfx(SND_BELLS, 0);   /* (a new stop) */
    s_was_before = before;
    s_last_at = w.flying ? -2 : w.at;

    /* the view: over Santa (tilted so his side of the Earth faces up), turned by the stick */
    float want_lat = (before || after ? 50.f : w.lat * 0.6f + 10.f) + s_spin_lat;
    if (want_lat > 89.f) want_lat = 89.f;
    if (want_lat < -89.f) want_lat = -89.f;
    const float want_lng = w.lng + s_spin_lng;
    view_set(s_view_lat + (want_lat - s_view_lat) * 0.08f, wrap180(s_view_lng + wrap180(want_lng - s_view_lng) * 0.08f));

    ring(GX, GY, RADIUS, 0x5C);
    santa_cycles[0] = uvm2_list_cycles();
    draw_coasts();
    santa_cycles[1] = uvm2_list_cycles();
    if (!before) draw_trail(&w);
    const int next = w.flying ? w.at : w.at + 1;
    if (!before && !after && next < s_stops) {      /* the next stop */
        float x, y, z;
        project(s_stop[next].lat, s_stop[next].lng, &x, &y, &z);
        if (z > 0.05f) ring(x, y, 3.f, 0x60);
    }
    {
        float x, y, z, nx, ny, nz;
        project(w.lat, w.lng, &x, &y, &z);
        const struct stop *n = &s_stop[next < s_stops ? next : s_stops - 1];
        project(n->lat, n->lng, &nx, &ny, &nz);
        if (z > 0.f) sleigh(x, y, nx < x - 0.5f);
    }

    s_tick++;
    santa_cycles[2] = uvm2_list_cycles();

    /* what is said */
    /* (every letter costs beam time: ~40 letters a frame is what fits beside the globe) */
    char line[64], num[32];
    if (before) {
        text_centred(126, "TAKEOFF IN", 2, 0x6C);
        hms(line, sizeof line, s_stop[0].dep - t);
        text_centred(116, line, 3, 0x7F);
    } else if (after) {
        text_centred(126, "SANTA IS HOME", 3, 0x7F);
    } else if (w.flying && w.at > 0) {
        /* flying: where to, where from, and how far is left (live, Santa moves slowly: the
         * distance is what shows he is moving) */
        const struct stop *to = &s_stop[w.at], *from = &s_stop[w.at - 1];
        text_centred(126, to->city, 3, 0x7F);
        snprintf(line, sizeof line, "FROM %.24s", from->city);
        text_centred(112, line, 2, 0x5C);
    } else {
        const struct stop *s = &s_stop[w.at];
        text_centred(126, s->city, 3, 0x7F);
        snprintf(line, sizeof line, "%.16s", s->region); text_centred(112, line, 2, 0x5C);
    }
    if (!before) {
        with_commas(num, sizeof num, w.presents);
        text_centred(-108, num, 3, 0x6C);
    }
    line[0] = 0;
    if (w.flying && w.at > 0 && !before && !after) {     /* the distance left to the next stop */
        const double km = great_circle_km(w.lat, w.lng, s_stop[w.at].lat, s_stop[w.at].lng);
        char d[24];                                 /* (in the units chosen on the title) */
        with_commas(d, sizeof d, s_miles ? km / 1.609344 : km);
        snprintf(line, sizeof line, s_miles ? "%s MILES TO GO" : "%s KM TO GO", d);
    }
    if (s_show_beam) snprintf(line, sizeof line, "BEAM %lu.%lu MS", (unsigned long)(s_beam_cycles / 1500),
                              (unsigned long)(s_beam_cycles / 150 % 10));
    else if (s_net_msg[0] && s_net != NET_FAILED) snprintf(line, sizeof line, "%s", s_net_msg);
    else if (s_demo && (int32_t)(s_say_demo_until - uvm2_now_us()) > 0) snprintf(line, sizeof line, "DEMO X%d", SPEEDS[s_speed_i]);
    if (line[0]) text_centred(-121, line, 2, 0x48);
    santa_cycles[3] = uvm2_list_cycles();
}

/* ── the title screen ── */
static void moon_outer(void *ctx, float t, float *x, float *y) { (void)ctx; *x = 62.f + 20.f * uvm2_fcos(t); *y = 34.f + 20.f * uvm2_fsin(t); }
static void moon_inner(void *ctx, float t, float *x, float *y) { (void)ctx; *x = 71.f + 21.93f * uvm2_fcos(t); *y = 34.f + 21.93f * uvm2_fsin(t); }
static void hill(void *ctx, float t, float *x, float *y)
{
    (void)ctx;
    *x = t;
    *y = -58.f + 9.f * uvm2_fsin(t * 0.028f) + 4.f * uvm2_fsin(t * 0.071f + 1.f);
}
static void draw_title(uint32_t frame)
{
    const float tt = frame * 0.02f;
    /* the moon: a crescent, its outer arc down the left and an inner arc back up (they meet at the tips) */
    uvm2_draw_intensity(0x60);
    uvm2_bz_begin();
    uvm2_bz_fn(moon_outer, 0, 1.5707963f, 4.7123890f, 3);
    uvm2_bz_fn(moon_inner, 0, 4.2888f, 1.9944f, 3);      /* (bottom tip to top tip by its left side, through pi) */
    uvm2_bz_draw();
    /* a snowy hill */
    uvm2_draw_intensity(0x50);
    uvm2_bz_begin();
    uvm2_bz_fn(hill, 0, -120.f, 120.f, 6);
    uvm2_bz_draw();
    /* the sleigh across the sky, a sparkling trail behind it */
    const float span = 420.f, px = -230.f + (float)fmodf(tt * 45.f, span);
    float trx[8], try_[8];
    for (int i = 0; i < 8; i++) {
        const float x = px - 14.f - i * 9.f;
        trx[i] = x; try_[i] = 4.f + 16.f * uvm2_fsin(x * 0.03f) - 3.f;
    }
    uvm2_draw_intensity(0x34);
    if (trx[0] > -125.f) {
        int n = 8;
        while (n > 2 && trx[n - 1] < -125.f) n--;
        uvm2_draw_spline(trx, try_, n);
    }
    s_tick++;
    sleigh_team(px, 4.f + 16.f * uvm2_fsin(px * 0.03f), 0, 2.2f, 2);      /* (each part shown once it is on the screen) */
    /* a few stars, twinkling */
    static const int8_t STARS[][2] = { { -100, 60 }, { -60, 40 }, { -20, 55 }, { 20, 30 }, { 100, 55 }, { -85, 10 } };
    for (int i = 0; i < 6; i++) {
        const int b = 0x30 + (int)(0x30 * (0.5f + 0.5f * uvm2_fsin(tt * 3.f + i * 1.7f)));
        uvm2_draw_intensity(b);
        uvm2_draw_move_abs(STARS[i][0] - 3, STARS[i][1]); uvm2_draw_delta(6, 0);
        uvm2_draw_move_abs(STARS[i][0], STARS[i][1] - 3); uvm2_draw_delta(0, 6);
    }
    char line[64];
    text_centred(122, "SANTA", 6, 0x7F);
    text_centred(96, "TRACKER", 4, 0x70);
    if ((frame / 25) & 1) text_centred(-78, "1  LIVE", 3, 0x7F);
    snprintf(line, sizeof line, "2  DEMO X%d", SPEEDS[s_speed_i]);
    text_centred(-93, line, 2, 0x60);
    text_centred(-105, s_miles ? "3  MILES   4  SPEED" : "3  KM   4  SPEED", 2, 0x50);
    if (s_net == NET_DONE) snprintf(line, sizeof line, "%d STOPS, %s", s_stops, s_have_time ? "LIVE" : "DEMO ONLY");
    else snprintf(line, sizeof line, "%s", s_net_msg[0] ? s_net_msg : "NO WIFI");
    text_centred(-118, line, 2, 0x44);
}

int main(void)
{
    uint8_t buttons = 0xFF, was = 0xFF;
    uint32_t axes = 0;
    uvm2_draw_curves_long();
    settings_load();
    if (load_route()) s_source = "THE CARD";
    else { builtin_route(); s_source = "BUILT IN"; }
    netlog("santa: %d stops (%s)", s_stops, s_source);
    demo_start();
    audio_load();
    music(SND_MUSIC_TITLE);
    s_last_us = uvm2_now_us();
    int title = 1;
    uint32_t frame = 0;
    for (;;) {
        frame++;
        const uint32_t now = uvm2_now_us(), dt = now - s_last_us;
        s_last_us = now;
        s_us_since_sync += dt;
        if (s_demo || !s_have_time) {
            s_demo_t += dt / 1e6 * SPEEDS[s_speed_i];
            if (s_demo_t > s_stop[s_stops - 1].arr + 20) demo_start();     /* (round again) */
        }

        const uint8_t down = (uint8_t)(was & ~buttons & 0x0Fu);
        was = buttons;
        if (title) {
            if (down & 3u) {
                title = 0;
                s_demo = (down & 2u) || !s_have_time;
                if (s_demo) { demo_start(); s_say_demo_until = uvm2_now_us() + 3000000u; }
                s_view_lat = 50.f; s_view_lng = 168.f;
                sfx(SND_START, 1);
                music(SND_MUSIC_FLIGHT);
            }
            if (down & 4u) { s_miles ^= 1; settings_save(); }
            if (down & 8u) { s_speed_i = (s_speed_i + 1) % (int)(sizeof SPEEDS / sizeof SPEEDS[0]); settings_save(); }
            net_poll();
            draw_title(frame);
            s_beam_cycles = uvm2_list_cycles();
            uvm2_frame_end();
            axes = uvm2_cached_axes;
            buttons = uvm2_cached_buttons;
            uvm2_frame_begin();
            netmon_poll();
            audio_frame();
            continue;
        }
        if (down & 1u) {
            if (s_demo && s_have_time) s_demo = 0;
            else { s_demo = 1; demo_start(); }
            s_say_demo_until = uvm2_now_us() + 3000000u;
        }
        if (down & 2u) { s_speed_i = (s_speed_i + 1) % (int)(sizeof SPEEDS / sizeof SPEEDS[0]); s_say_demo_until = uvm2_now_us() + 3000000u;
                         settings_save(); }
        if (down & 4u) s_spin_lat = s_spin_lng = 0.f;
        if (down & 8u) s_show_beam ^= 1;
        const int sx = (int8_t)(axes >> 24), sy = (int8_t)(axes >> 16);
        /* the stick turns the view away from Santa, never past the edge of the globe, and
         * let go it comes back to him: Santa is always in sight */
        if (sx > STICK || sx < -STICK) s_spin_lng += sx > 0 ? 2.f : -2.f;
        else s_spin_lng *= 0.96f;
        if (sy > STICK || sy < -STICK) s_spin_lat += sy > 0 ? 1.5f : -1.5f;
        else s_spin_lat *= 0.96f;
        if (s_spin_lng > SPIN_MAX) s_spin_lng = SPIN_MAX;
        if (s_spin_lng < -SPIN_MAX) s_spin_lng = -SPIN_MAX;
        if (s_spin_lat > SPIN_MAX) s_spin_lat = SPIN_MAX;
        if (s_spin_lat < -SPIN_MAX) s_spin_lat = -SPIN_MAX;

        net_poll();
        draw();
        s_beam_cycles = uvm2_list_cycles();

        uvm2_frame_end();
        axes = uvm2_cached_axes;        /* (the beam's core reads the console between its frames) */
        buttons = uvm2_cached_buttons;
        uvm2_frame_begin();
        netmon_poll();
        audio_frame();
    }
}
