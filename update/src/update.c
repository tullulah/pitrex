/* update.c — the system updated over the WiFi (issue #1).
 *
 * THE VERSIONS: GitHub's list of this repository's releases (its API, over HTTPS through the
 * menu's network monitor, as the radio and the podcasts do), every one, the release
 * candidates too, newest first. The one this card runs is marked.
 *
 * ONE PICKED: its update.txt (the release's own asset, written by the CI: version, file, size,
 * sha256), then its system zip, whole, into memory. Its size and its SHA-256 are checked, and
 * every file in it against its CRC, BEFORE anything is written: a download that failed or a zip
 * that is not what update.txt says leaves the card as it was.
 *
 * THEN THE CARD: every file of the zip written at the card's top. config/ is never in it (the
 * WiFi, the calibration, the radio list are the card's own), and the CI makes sure of it.
 *
 * THE MENU IS RESIDENT: going back to it keeps the old one. The new one starts when the console
 * is switched off and on again, and the screen says so.
 *
 * The zip is STORED (the CI makes it with zip -0): there is no inflater here.
 *
 *   list      up/down a version      1 update to it
 *   asked     1 yes                  2 no
 *   failed    1 back to the list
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
#include "netmon_client.h"
#include "http.h"
#include "bearssl.h"

uint32_t uvm2_now_us(void);
extern volatile uint8_t  uvm2_cached_buttons;       /* active low, J1 in bits 0-3 */
extern volatile uint32_t uvm2_cached_axes;          /* J1X << 24 | J1Y << 16 */

#ifndef UPDATE_VERSION
#define UPDATE_VERSION "?"
#endif
#define REPO      "tullulah/pitrex"
#define LIST_URL  "https://api.github.com/repos/" REPO "/releases?per_page=30"
#define FILE_URL  "https://github.com/" REPO "/releases/download/%s/%s"

enum { MAX_VERSIONS = 30, TAG_MAX = 40, ROWS = 8, STICK = 64, REPEAT_FIRST = 18, REPEAT_EVERY = 6,
       LIST_MAX = 2u << 20,              /* the releases' JSON, their notes included */
       INFO_MAX = 1024,
       ZIP_MAX = 128u << 20,             /* a system zip: 36 MB today */
       STALL_US = 30000000 };

enum { S_LIST_LOADING, S_LIST, S_INFO_LOADING, S_ASK, S_DOWNLOADING, S_INSTALLING, S_DONE, S_FAILED };
static int s_state = S_LIST_LOADING;
static char s_error[96];

static struct { char tag[TAG_MAX]; int rc; } s_ver[MAX_VERSIONS];
static int s_vers, s_cursor, s_top;

static struct { char version[TAG_MAX], file[128], sha[65]; uint32_t size; } s_info;

static uint8_t *s_buf;                   /* what is being downloaded */
static uint32_t s_len, s_max, s_last_us;
static uint32_t s_written, s_files, s_files_total;
static uint32_t s_frame;

void uvm2_redraw_keep(int on);
static void fail(const char *why)
{
    uvm2_redraw_keep(0);
    snprintf(s_error, sizeof s_error, "%s", why);
    netlog("update: %s", why);
    http_close();
    s_state = S_FAILED;
}

/* ── the text ── */
static int text_w(const char *t, int scale) { return (int)strlen(t) * ((7 * scale) >> 1); }
static void text_centred(int y, const char *s, int scale, int bright)
{
    char t[120];
    size_t o = 0;
    for (; *s && o + 1 < sizeof t; s++) t[o++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
    t[o] = 0;
    uvm2_print_text(-text_w(t, scale) / 2, y, t, scale, bright);
}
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
    default:              return "NO WIFI";
    }
}

/* ── a download into memory: started, then moved on every frame ── */
static int fetch(const char *url, uint32_t max)
{
    s_len = 0;
    s_max = max;
    if (!s_buf) s_buf = malloc(ZIP_MAX + 1);
    if (!s_buf) { fail("NO MEMORY"); return 0; }
    struct http_request r = { url, 0, 0 };
    if (!http_get(&r)) { fail(http_message()); return 0; }
    s_last_us = uvm2_now_us();
    netlog("update: GET %s", url);
    return 1;
}
/* 1 while it goes on, 2 when it is whole, 0 when it failed (s_error says why) */
static int fetch_poll(void)
{
    const int st = http_poll();
    if (st == HTTP_FAILED) { fail(http_message()); return 0; }
    if ((st == HTTP_BODY || st == HTTP_DONE) && http_status() != 200) {
        char m[48]; snprintf(m, sizeof m, "THE SERVER SAID %d", http_status());
        fail(m); return 0;
    }
    for (int k = 0; k < 64; k++) {
        const int room = (int)(s_max - s_len);
        if (room <= 0) { fail("TOO BIG"); return 0; }
        const int n = http_read(s_buf + s_len, room > 65536 ? 65536 : room);
        if (n <= 0) break;
        s_len += (uint32_t)n;
        s_last_us = uvm2_now_us();
    }
    if (st == HTTP_DONE && http_available() <= 0 && http_buffered() <= 0) {
        s_buf[s_len] = 0;
        http_close();
        return 2;
    }
    if ((uint32_t)(uvm2_now_us() - s_last_us) > STALL_US) { fail("THE DOWNLOAD STOPPED"); return 0; }
    return 1;
}

/* ── the versions: "tag_name" and then "prerelease" of each release, in the order given ── */
static const char *json_string(const char *p, const char *key, char *out, size_t max)
{
    const char *k = strstr(p, key);
    if (!k) return 0;
    const char *q = strchr(k + strlen(key), '"');
    if (!q) return 0;
    q++;
    size_t o = 0;
    while (*q && *q != '"' && o + 1 < max) out[o++] = *q++;
    out[o] = 0;
    return q;
}
static void parse_versions(void)
{
    s_vers = 0;
    const char *p = (const char *)s_buf;
    char tag[TAG_MAX];
    while (s_vers < MAX_VERSIONS && (p = json_string(p, "\"tag_name\":", tag, sizeof tag))) {
        const char *pre = strstr(p, "\"prerelease\":");
        snprintf(s_ver[s_vers].tag, TAG_MAX, "%s", tag);
        s_ver[s_vers].rc = pre && strncmp(pre + 13, "true", 4) == 0;
        s_vers++;
    }
    netlog("update: %d versions", s_vers);
}

/* ── update.txt ── */
static int parse_info(void)
{
    memset(&s_info, 0, sizeof s_info);
    for (char *line = (char *)s_buf; line && *line; ) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = 0;
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = 0;
            const char *v = eq + 1;
            if (!strcmp(line, "version")) snprintf(s_info.version, sizeof s_info.version, "%s", v);
            else if (!strcmp(line, "file")) snprintf(s_info.file, sizeof s_info.file, "%s", v);
            else if (!strcmp(line, "size")) s_info.size = (uint32_t)strtoul(v, 0, 10);
            else if (!strcmp(line, "sha256")) snprintf(s_info.sha, sizeof s_info.sha, "%s", v);
        }
        line = nl ? nl + 1 : 0;
    }
    return s_info.file[0] && s_info.size && strlen(s_info.sha) == 64;
}

/* ── checking it ── */
/* THE SCREEN STAYS LIT while the download is checked and written (the first Zero flickered: it
 * has one core, and a SHA-256 of 36 MB, or a file of 3 MB written, is many frames). With
 * uvm2_redraw_keep on, the last picture is drawn again whenever uvm2_redraw_wait is called: the
 * card's driver calls it between its transfers, and the checks here every KEEP_LIT bytes. */
enum { KEEP_LIT = 16384 };
void uvm2_redraw_keep(int on);
void uvm2_redraw_wait(void);
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    static uint32_t table[256];
    if (!table[1]) for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        table[i] = c;
    }
    uint32_t c = 0xFFFFFFFFu;
    while (n) {
        uint32_t k = n < KEEP_LIT ? n : KEEP_LIT;
        n -= k;
        while (k--) c = table[(c ^ *p++) & 0xFF] ^ (c >> 8);
        uvm2_redraw_wait();
    }
    return ~c;
}
static int sha_matches(void)
{
    br_sha256_context c;
    uint8_t d[32];
    char hex[65];
    br_sha256_init(&c);
    for (uint32_t at = 0; at < s_len; at += KEEP_LIT) {
        br_sha256_update(&c, s_buf + at, s_len - at < KEEP_LIT ? s_len - at : KEEP_LIT);
        uvm2_redraw_wait();
    }
    br_sha256_out(&c, d);
    for (int i = 0; i < 32; i++) snprintf(hex + 2 * i, 3, "%02x", d[i]);
    return strcmp(hex, s_info.sha) == 0;
}
static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

/* The zip's central directory: each entry's name, size, CRC and where its data is. */
typedef struct { const uint8_t *cd; uint32_t entries; } zip_t;
static int zip_find(zip_t *z)
{
    if (s_len < 22) return 0;
    for (uint32_t i = s_len - 22; i + 1 > 0 && s_len - i < 65558u; i--) {
        if (le32(s_buf + i) == 0x06054b50u) {
            const uint32_t at = le32(s_buf + i + 16);
            if (at >= s_len) return 0;
            z->cd = s_buf + at;
            z->entries = le16(s_buf + i + 10);
            return 1;
        }
    }
    return 0;
}
/* the next entry after *p: its name (copied), its data and its size; 0 at the end or on damage */
static int zip_next(const uint8_t **p, char *name, size_t max, const uint8_t **data, uint32_t *size, int *ok)
{
    const uint8_t *c = *p;
    if ((uint32_t)(c - s_buf) + 46 > s_len || le32(c) != 0x02014b50u) return 0;
    const uint32_t method = le16(c + 10), crc = le32(c + 16), csize = le32(c + 20), usize = le32(c + 24);
    const uint32_t nlen = le16(c + 28), xlen = le16(c + 30), clen = le16(c + 32), local = le32(c + 42);
    const uint32_t n = nlen < max - 1 ? nlen : (uint32_t)max - 1;
    memcpy(name, c + 46, n); name[n] = 0;
    *p = c + 46 + nlen + xlen + clen;
    if (local + 30 > s_len || le32(s_buf + local) != 0x04034b50u) { *ok = 0; return 1; }
    const uint32_t start = local + 30 + le16(s_buf + local + 26) + le16(s_buf + local + 28);
    *data = s_buf + start;
    *size = usize;
    *ok = method == 0 && csize == usize && start + usize <= s_len && crc32(*data, usize) == crc;
    return 1;
}
static int zip_check(void)
{
    zip_t z;
    if (!zip_find(&z)) { fail("NOT A ZIP"); return 0; }
    const uint8_t *p = z.cd, *data;
    char name[256];
    uint32_t size;
    int ok;
    s_files_total = 0;
    while (zip_next(&p, name, sizeof name, &data, &size, &ok)) {
        if (!ok) { char m[96]; snprintf(m, sizeof m, "DAMAGED: %.60s", name); fail(m); return 0; }
        if (!strncmp(name, "config/", 7)) { fail("THE UPDATE HAS A config/"); return 0; }
        if (name[strlen(name) - 1] != '/') s_files_total++;
    }
    return 1;
}

/* ── the card: one file a frame, so the screen keeps saying how far it is ── */
static const uint8_t *s_next;
static int install_step(void)
{
    const uint8_t *data;
    char name[256], path[260];
    uint32_t size;
    int ok;
    if (!zip_next(&s_next, name, sizeof name, &data, &size, &ok)) return 2;
    if (name[strlen(name) - 1] == '/') return 1;                 /* a folder: made with its files */
    snprintf(path, sizeof path, "/%s", name);
    if (!uvm2_sd_write(path, data, size)) { char m[96]; snprintf(m, sizeof m, "COULD NOT WRITE %.50s", name); fail(m); return 0; }
    s_files++;
    s_written += size;
    return 1;
}

/* ── the screens ── */
static void draw(void)
{
    char line[96];
    text_centred(118, "UPDATE", 3, 0x7F);
    snprintf(line, sizeof line, "THIS CARD: %s", UPDATE_VERSION);
    text_centred(100, line, 2, 0x50);
    switch (s_state) {
    case S_LIST_LOADING:
        text_centred(40, network_line(), 2, 0x60);
        snprintf(line, sizeof line, "READING THE VERSIONS: %lu KB", (unsigned long)(s_len / 1024u));
        text_centred(20, line, 2, 0x50);
        break;
    case S_LIST:
        if (s_cursor < s_top) s_top = s_cursor;
        if (s_cursor >= s_top + ROWS) s_top = s_cursor - ROWS + 1;
        for (int i = 0; i < ROWS && s_top + i < s_vers; i++) {
            const int k = s_top + i;
            snprintf(line, sizeof line, "%s%s%s", s_ver[k].tag, s_ver[k].rc ? "  (RC)" : "",
                     strcmp(s_ver[k].tag, UPDATE_VERSION) == 0 ? "  <- THIS ONE" : "");
            text_centred(72 - i * 18, line, 2, k == s_cursor ? 0x7F : 0x38);
        }
        text_centred(-114, "1 UPDATE TO IT", 2, 0x40);
        break;
    case S_INFO_LOADING:
        snprintf(line, sizeof line, "ASKING FOR %s", s_ver[s_cursor].tag);
        text_centred(30, line, 2, 0x60);
        break;
    case S_ASK:
        snprintf(line, sizeof line, "UPDATE TO %s?", s_info.version);
        text_centred(40, line, 3, 0x7F);
        snprintf(line, sizeof line, "%lu MB TO DOWNLOAD", (unsigned long)((s_info.size + (1u << 20) - 1) >> 20));
        text_centred(10, line, 2, 0x60);
        text_centred(-10, "YOUR SETTINGS (CONFIG/) ARE KEPT", 2, 0x50);
        text_centred(-114, "1 YES   2 NO", 2, 0x60);
        break;
    case S_DOWNLOADING:
        snprintf(line, sizeof line, "DOWNLOADING %s", s_info.version);
        text_centred(40, line, 2, 0x7F);
        snprintf(line, sizeof line, "%lu / %lu MB", (unsigned long)(s_len >> 20), (unsigned long)(s_info.size >> 20));
        text_centred(16, line, 2, 0x60);
        { const int w = 200, x = s_info.size ? (int)((int64_t)w * s_len / s_info.size) : 0;
          uvm2_draw_intensity(0x30); uvm2_draw_move_abs(-100, 0); uvm2_draw_delta(w, 0);
          uvm2_draw_intensity(0x7F); uvm2_draw_move_abs(-100, 0); if (x > 0) uvm2_draw_delta(x, 0); }
        text_centred(-114, "2 STOP", 2, 0x40);
        break;
    case S_INSTALLING:
        text_centred(40, "WRITING THE CARD", 2, 0x7F);
        snprintf(line, sizeof line, "%lu / %lu FILES", (unsigned long)s_files, (unsigned long)s_files_total);
        text_centred(16, line, 2, 0x60);
        text_centred(-20, "DO NOT SWITCH OFF", 2, 0x7F);
        break;
    case S_DONE:
        snprintf(line, sizeof line, "%s IS ON THE CARD", s_info.version);
        text_centred(40, line, 2, 0x7F);
        text_centred(10, "SWITCH THE CONSOLE OFF AND ON", 2, 0x7F);
        text_centred(-10, "TO START IT", 2, 0x60);
        break;
    case S_FAILED:
        text_centred(40, s_error, 2, 0x7F);
        text_centred(16, "THE CARD WAS NOT CHANGED", 2, s_written ? 0 : 0x50);
        text_centred(-114, "1 BACK", 2, 0x40);
        break;
    }
}

int main(void)
{
    uint8_t buttons = 0xFF, was = 0xFF;
    uint32_t axes = 0;
    int held = 0, repeat = 0, started = 0;
    char url[HTTP_URL_MAX];
    netlog("update: this card is %s", UPDATE_VERSION);
    for (;;) {
        const uint8_t down = (uint8_t)(was & ~buttons & 0x0Fu);
        was = buttons;
        const int sy = (int8_t)(axes >> 16);
        const int dy = sy > STICK ? -1 : sy < -STICK ? 1 : 0;
        int step = 0;
        if (dy != held) { held = dy; repeat = REPEAT_FIRST; step = dy; }
        else if (dy && --repeat <= 0) { repeat = REPEAT_EVERY; step = dy; }

        switch (s_state) {
        case S_LIST_LOADING:
            /* the network first: the monitor says when it is up */
            if (!started) { if (NETMON->magic == NETMON_MAGIC && NETMON->state == NETMON_UP) started = fetch(LIST_URL, LIST_MAX); break; }
            { const int r = fetch_poll();
              if (r == 2) { parse_versions(); s_state = s_vers ? S_LIST : (fail("NO VERSIONS FOUND"), S_FAILED); } }
            break;
        case S_LIST:
            if (s_vers) s_cursor = (s_cursor + step + s_vers) % s_vers;
            if (down & 1u) {
                snprintf(url, sizeof url, FILE_URL, s_ver[s_cursor].tag, "update.txt");
                if (fetch(url, INFO_MAX)) s_state = S_INFO_LOADING;
            }
            break;
        case S_INFO_LOADING: {
            const int r = fetch_poll();
            if (r == 2) {
                if (!parse_info()) fail("THAT VERSION HAS NO UPDATE");
                else if (s_info.size > ZIP_MAX) fail("THE UPDATE IS TOO BIG");
                else s_state = S_ASK;
            } else if (r == 0 && strstr(s_error, "404")) fail("THAT VERSION HAS NO UPDATE");
            break;
        }
        case S_ASK:
            if (down & 2u) s_state = S_LIST;
            else if (down & 1u) {
                snprintf(url, sizeof url, FILE_URL, s_ver[s_cursor].tag, s_info.file);
                if (fetch(url, ZIP_MAX)) s_state = S_DOWNLOADING;
            }
            break;
        case S_DOWNLOADING: {
            if (down & 2u) { http_close(); s_state = S_LIST; break; }
            const int r = fetch_poll();
            if (r == 2) {
                netlog("update: %lu bytes", (unsigned long)s_len);
                if (s_len != s_info.size) fail("THE SIZE IS WRONG");
                else if (uvm2_redraw_keep(1), !sha_matches()) fail("THE SHA-256 IS WRONG");
                else if (zip_check()) {
                    zip_t z; zip_find(&z);
                    s_next = z.cd; s_files = 0; s_written = 0;
                    s_state = S_INSTALLING;
                }
            }
            break;
        }
        case S_INSTALLING: {
            const int r = install_step();
            if (r == 2) {
                netlog("update: %lu files written, %s", (unsigned long)s_files, s_info.version);
                /* the menu waiting in memory is the old one: this mark makes it ask for the power
                 * to be switched off and on (vmmenu/src/vmm_uvm2.c, update_pending) */
                uvm2_sd_write("/update.pending", (const unsigned char *)s_info.version, (uint32_t)strlen(s_info.version));
                uvm2_redraw_keep(0);
                s_state = S_DONE;
            }
            break;
        }
        case S_DONE:
            break;
        case S_FAILED:
            if (down & 1u) { s_state = s_vers ? S_LIST : S_LIST_LOADING; started = 0; s_written = 0; }
            break;
        }

        draw();
        s_frame++;
        uvm2_frame_end();
        axes = uvm2_cached_axes;
        buttons = uvm2_cached_buttons;
        uvm2_frame_begin();
        netmon_poll();
    }
}
