/* feed.c — see feed.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "feed.h"

enum { TAG_MAX = 2048, ENT_MAX = 12 };
enum { S_TEXT, S_LT, S_TAG, S_BANG, S_CDATA, S_COMMENT, S_SKIP_PI, S_SKIP_DECL };
enum { C_NONE, C_TITLE, C_ITEM_TITLE, C_DATE, C_DURATION };

static struct {
    int state;
    char tag[TAG_MAX + 1]; int tag_len; char quote;
    char bang[10]; int bang_len;
    char end3[3];                           /* the last three characters, for "]]>", "-->", "?>" */
    char ent[ENT_MAX + 1]; int ent_len, in_ent;
    int in_item, in_image, title_done;
    struct feed_item *cur;
    int capture;
    char cap[FEED_URL]; int cap_len;
} p;

void feed_begin(struct feed *f)
{
    memset(f, 0, sizeof *f);
    memset(&p, 0, sizeof p);
}

int feed_full(const struct feed *f) { return f->items >= FEED_ITEMS; }

/* ── text ── */
static void put_utf8(char *dst, int *len, int max, unsigned cp)
{
    char b[4]; int n;
    if (cp < 0x80) { b[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 63)); n = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | cp >> 12); b[1] = (char)(0x80 | (cp >> 6 & 63)); b[2] = (char)(0x80 | (cp & 63)); n = 3; }
    else { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | (cp >> 12 & 63)); b[2] = (char)(0x80 | (cp >> 6 & 63)); b[3] = (char)(0x80 | (cp & 63)); n = 4; }
    if (*len + n < max) { memcpy(dst + *len, b, (size_t)n); *len += n; }
}
/* an entity's name (between & and ;) to its character; 0 if it is not one known */
static unsigned entity(const char *e)
{
    if (e[0] == '#') return e[1] == 'x' || e[1] == 'X' ? (unsigned)strtoul(e + 2, 0, 16) : (unsigned)strtoul(e + 1, 0, 10);
    if (!strcmp(e, "amp")) return '&';
    if (!strcmp(e, "lt")) return '<';
    if (!strcmp(e, "gt")) return '>';
    if (!strcmp(e, "quot")) return '"';
    if (!strcmp(e, "apos")) return '\'';
    if (!strcmp(e, "nbsp")) return ' ';
    return 0;
}
static void cap_char(char c)
{
    if (p.capture && p.cap_len + 1 < (int)sizeof p.cap) p.cap[p.cap_len++] = c;
}
static void cap_text(char c)
{   /* text with its entities */
    if (!p.capture) return;
    if (p.in_ent) {
        if (c == ';') {
            p.ent[p.ent_len] = 0; p.in_ent = 0;
            const unsigned cp = entity(p.ent);
            if (cp) put_utf8(p.cap, &p.cap_len, (int)sizeof p.cap, cp);
            return;
        }
        if (p.ent_len < ENT_MAX) { p.ent[p.ent_len++] = c; return; }
        p.in_ent = 0;                       /* (too long: not an entity; dropped) */
        return;
    }
    if (c == '&') { p.in_ent = 1; p.ent_len = 0; return; }
    cap_char(c);
}

/* the captured text, its spaces at both ends and its runs of white space made one */
static void cap_done(char *dst, int max)
{
    int o = 0, space = 0;
    for (int i = 0; i < p.cap_len; i++) {
        const char c = p.cap[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') { space = o > 0; continue; }
        if (space && o + 1 < max) dst[o++] = ' ';
        space = 0;
        if (o + 1 < max) dst[o++] = c;
    }
    /* cut short, never in the middle of a UTF-8 letter */
    if (o >= max - 1) {
        int k = o;
        while (k > 0 && ((unsigned char)dst[k - 1] & 0xC0) == 0x80) k--;          /* back over the letter's tail */
        if (k > 0 && ((unsigned char)dst[k - 1] & 0xC0) == 0xC0) {                 /* its head: is it whole? */
            const unsigned char h = (unsigned char)dst[k - 1];
            const int len = h >= 0xF0 ? 4 : h >= 0xE0 ? 3 : 2;
            if (o - (k - 1) < len) o = k - 1;
        }
    }
    dst[o < max ? o : max - 1] = 0;
}

static uint32_t duration(const char *s)
{   /* "1218", "20:18", "1:20:18" (and "20:18.5") */
    uint32_t t = 0, part = 0;
    for (; *s && *s != '.'; s++) {
        if (*s >= '0' && *s <= '9') part = part * 10u + (uint32_t)(*s - '0');
        else if (*s == ':') { t = (t + part) * 60u; part = 0; }
        else break;
    }
    return t + part;
}
static void short_date(char *dst, int max, const char *s)
{   /* "Mon, 08 Dec 2026 10:00:00 -0500" -> "8 DEC 2026" */
    const char *c = strchr(s, ',');
    if (c) s = c + 1;
    while (*s == ' ') s++;
    int day = atoi(s);
    while (*s && *s != ' ') s++;
    while (*s == ' ') s++;
    char mon[4] = { 0 };
    for (int i = 0; i < 3 && s[i] && s[i] != ' '; i++) mon[i] = (char)(s[i] >= 'a' && s[i] <= 'z' ? s[i] - 32 : s[i]);
    while (*s && *s != ' ') s++;
    while (*s == ' ') s++;
    const int year = atoi(s);
    if (day > 0 && year > 0) snprintf(dst, (size_t)max, "%d %s %d", day, mon, year);
    else dst[0] = 0;
}

/* ── tags ── */
/* an attribute's value, its entities decoded; 0 if the tag has none of that name */
static int attr(const char *tag, const char *name, char *dst, int max)
{
    const size_t n = strlen(name);
    for (const char *s = tag; (s = strstr(s, name)) != 0; s += n) {
        if (s > tag && s[-1] != ' ' && s[-1] != '\t' && s[-1] != '\n' && s[-1] != '\r') continue;
        const char *v = s + n;
        while (*v == ' ') v++;
        if (*v != '=') continue;
        v++;
        while (*v == ' ') v++;
        const char q = *v;
        if (q != '"' && q != '\'') continue;
        v++;
        int o = 0;
        while (*v && *v != q) {
            if (*v == '&') {
                const char *semi = strchr(v, ';');
                char e[ENT_MAX + 1];
                if (semi && semi - v - 1 <= ENT_MAX) {
                    memcpy(e, v + 1, (size_t)(semi - v - 1)); e[semi - v - 1] = 0;
                    const unsigned cp = entity(e);
                    if (cp) { put_utf8(dst, &o, max, cp); v = semi + 1; continue; }
                }
            }
            if (o + 1 < max) dst[o++] = *v;
            v++;
        }
        dst[o] = 0;
        return 1;
    }
    return 0;
}

static void start_capture(int what) { p.capture = what; p.cap_len = 0; p.in_ent = 0; }

static void tag_done(struct feed *f)
{
    p.tag[p.tag_len] = 0;
    const int closing = p.tag[0] == '/';
    const char *t = p.tag + closing;
    char name[40];
    int n = 0;
    while (t[n] && t[n] != ' ' && t[n] != '\t' && t[n] != '\n' && t[n] != '\r' && t[n] != '/' && n + 1 < (int)sizeof name) { name[n] = t[n]; n++; }
    name[n] = 0;
    const int self_closing = p.tag_len > 0 && p.tag[p.tag_len - 1] == '/';

    if (!closing) {
        if (!strcmp(name, "item")) {
            p.in_item = 1;
            p.cur = f->items < FEED_ITEMS ? &f->item[f->items] : 0;
            if (p.cur) memset(p.cur, 0, sizeof *p.cur);
        } else if (!strcmp(name, "image") && !p.in_item) {
            if (!self_closing) p.in_image = 1;
        } else if (!strcmp(name, "title") && !self_closing) {
            if (p.in_item && p.cur) start_capture(C_ITEM_TITLE);
            else if (!p.in_item && !p.in_image && !p.title_done) start_capture(C_TITLE);
        } else if (p.in_item && p.cur && !strcmp(name, "pubDate") && !self_closing) {
            start_capture(C_DATE);
        } else if (p.in_item && p.cur && !strcmp(name, "itunes:duration") && !self_closing) {
            start_capture(C_DURATION);
        } else if (p.in_item && p.cur && !strcmp(name, "enclosure") && !p.cur->url[0]) {
            char v[24];
            attr(p.tag, "url", p.cur->url, sizeof p.cur->url);
            attr(p.tag, "type", p.cur->type, sizeof p.cur->type);
            if (attr(p.tag, "length", v, sizeof v)) p.cur->bytes = (uint32_t)strtoul(v, 0, 10);
        } else if (p.in_item && p.cur && !strcmp(name, "media:content") && !p.cur->url[0]) {
            char type[24] = "";
            attr(p.tag, "type", type, sizeof type);
            if (!strncmp(type, "audio", 5)) {
                attr(p.tag, "url", p.cur->url, sizeof p.cur->url);
                snprintf(p.cur->type, sizeof p.cur->type, "%s", type);
            }
        }
        return;
    }
    /* closing */
    if (!strcmp(name, "item")) {
        if (p.cur && p.cur->url[0]) f->items++;
        p.in_item = 0; p.cur = 0;
    } else if (!strcmp(name, "image")) {
        p.in_image = 0;
    } else if (p.capture == C_TITLE && !strcmp(name, "title")) {
        cap_done(f->title, sizeof f->title); p.title_done = 1; p.capture = C_NONE;
    } else if (p.capture == C_ITEM_TITLE && !strcmp(name, "title")) {
        if (p.cur) cap_done(p.cur->title, sizeof p.cur->title);
        p.capture = C_NONE;
    } else if (p.capture == C_DATE && !strcmp(name, "pubDate")) {
        char d[64]; cap_done(d, sizeof d);
        if (p.cur) short_date(p.cur->date, sizeof p.cur->date, d);
        p.capture = C_NONE;
    } else if (p.capture == C_DURATION && !strcmp(name, "itunes:duration")) {
        char d[32]; cap_done(d, sizeof d);
        if (p.cur) p.cur->seconds = duration(d);
        p.capture = C_NONE;
    }
}

static int ends(const char *s)
{   /* the last characters seen are s */
    const int n = (int)strlen(s);
    return !memcmp(p.end3 + 3 - n, s, (size_t)n);
}

void feed_put(struct feed *f, const char *data, int n)
{
    f->read += (uint32_t)n;
    for (int i = 0; i < n; i++) {
        const char c = data[i];
        p.end3[0] = p.end3[1]; p.end3[1] = p.end3[2]; p.end3[2] = c;
        switch (p.state) {
        case S_TEXT:
            if (c == '<') { p.state = S_LT; p.in_ent = 0; }
            else cap_text(c);
            break;
        case S_LT:
            if (c == '!') { p.state = S_BANG; p.bang_len = 0; }
            else if (c == '?') p.state = S_SKIP_PI;
            else { p.state = S_TAG; p.tag_len = 0; p.quote = 0; p.tag[p.tag_len++] = c; }
            break;
        case S_TAG:
            if (p.quote) { if (c == p.quote) p.quote = 0; }
            else if (c == '"' || c == '\'') p.quote = c;
            else if (c == '>') { tag_done(f); p.state = S_TEXT; break; }
            if (p.tag_len < TAG_MAX) p.tag[p.tag_len++] = c;
            break;
        case S_BANG:
            p.bang[p.bang_len++] = c;
            if (p.bang_len == 7 && !memcmp(p.bang, "[CDATA[", 7)) { p.state = S_CDATA; break; }
            if (p.bang_len == 2 && !memcmp(p.bang, "--", 2)) { p.state = S_COMMENT; p.end3[0] = p.end3[1] = p.end3[2] = 0; break; }
            if (c == '>') { p.state = S_TEXT; break; }
            if (p.bang_len >= 7 || (p.bang[0] != '[' && p.bang[0] != '-')) p.state = S_SKIP_DECL;
            break;
        case S_CDATA:
            if (c == '>' && ends("]]>")) {
                if (p.cap_len >= 2 && p.capture) p.cap_len -= 2;     /* ("]]" went in already) */
                p.state = S_TEXT;
            } else cap_char(c);
            break;
        case S_COMMENT:
            if (c == '>' && ends("-->")) p.state = S_TEXT;
            break;
        case S_SKIP_PI:
            if (c == '>' && ends("?>")) p.state = S_TEXT;
            break;
        case S_SKIP_DECL:
            if (c == '>') p.state = S_TEXT;
            break;
        }
    }
}
