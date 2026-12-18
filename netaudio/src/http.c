/* http.c — see http.h. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "http.h"
#include "conn.h"
#include "netmon_sock.h"

uint32_t uvm2_now_us(void);
void netlog(const char *fmt, ...);

enum { HEADER_MAX = 8192,
       HEADER_US = 15000000,        /* connected, and no whole answer in this long */
       OPEN_US = 30000000 };        /* the name, the connection and the handshake, at most */

static struct {
    int state, status, redirects, icy;
    uint32_t from, body_from, total;
    uint32_t body_left;             /* of this answer's body (Content-Length), or UINT32_MAX when not said */
    char url[HTTP_URL_MAX];
    char host[NETMON_SOCK_HOST], path[HTTP_URL_MAX];
    unsigned port;
    int tls;
    char req[HTTP_URL_MAX + NETMON_SOCK_HOST + 256];
    int req_len, req_sent;          /* the request, and how much of it has gone */
    uint32_t since_us, last_byte_us;
    char message[64];
    char header[HEADER_MAX + 1];
    int header_len;
} h;

static void say(const char *m) { snprintf(h.message, sizeof h.message, "%s", m); }
static void failed(const char *why)
{
    netlog("http: %s: %s", h.url, why);
    conn_close();
    say(why);
    h.state = HTTP_FAILED;
}

static int parse_url(const char *url)
{
    const char *p = url;
    if (!strncasecmp(p, "https://", 8)) { h.tls = 1; p += 8; }
    else if (!strncasecmp(p, "http://", 7)) { h.tls = 0; p += 7; }
    else { say("NOT AN HTTP ADDRESS"); return 0; }
    const char *slash = strchr(p, '/'), *end = slash ? slash : p + strlen(p);
    const char *q = memchr(p, '?', (size_t)(end - p));
    if (q) end = q;                                     /* ("host?query": the path starts at the '?') */
    const char *colon = memchr(p, ':', (size_t)(end - p));
    const size_t hl = (size_t)((colon ? colon : end) - p);
    if (!hl || hl >= sizeof h.host) { say("BAD ADDRESS"); return 0; }
    memcpy(h.host, p, hl); h.host[hl] = 0;
    h.port = colon ? (unsigned)atoi(colon + 1) : h.tls ? 443u : 80u;
    if (!h.port || h.port > 65535u) { say("BAD PORT"); return 0; }
    if (*end == '?') snprintf(h.path, sizeof h.path, "/%s", end);
    else snprintf(h.path, sizeof h.path, "%s", *end ? end : "/");
    /* a space would end the request line: sent as %20 */
    static char clean[HTTP_URL_MAX];
    size_t o = 0;
    for (const char *s = h.path; *s && o + 4 < sizeof clean; s++) {
        if (*s == ' ') { memcpy(clean + o, "%20", 3); o += 3; } else clean[o++] = *s;
    }
    clean[o] = 0;
    snprintf(h.path, sizeof h.path, "%s", clean);
    snprintf(h.url, sizeof h.url, "%s", url);
    return 1;
}

static int start(const char *url)
{
    if (!parse_url(url)) { h.state = HTTP_FAILED; return 0; }
    h.header_len = 0;
    h.status = 0;
    h.req_len = h.req_sent = 0;
    if (!conn_open(h.host, h.port, h.tls)) { say(conn_error()); h.state = HTTP_FAILED; return 0; }
    h.state = HTTP_CONNECTING;
    h.since_us = uvm2_now_us();
    say(h.tls ? "CONNECTING (TLS)" : "CONNECTING");
    return 1;
}

int http_get(const struct http_request *r)
{
    http_close();
    h.from = r->from;
    h.icy = r->icy;
    h.redirects = 0;
    h.body_from = h.total = 0;
    netlog("http: %s%s", r->url, r->from ? " (from a byte on)" : "");
    return start(r->url);
}

void http_close(void)
{
    if (h.state != HTTP_IDLE) conn_close();
    h.state = HTTP_IDLE;
}

int http_state(void) { return h.state; }
const char *http_message(void) { return h.message; }
int http_status(void) { return h.status; }
const char *http_url(void) { return h.url; }
uint32_t http_body_from(void) { return h.body_from; }
uint32_t http_total(void) { return h.total; }
uint32_t http_last_byte_us(void) { return h.last_byte_us; }

const char *http_header(const char *name)
{
    const size_t n = strlen(name);
    for (const char *p = strstr(h.header, "\r\n"); p && p[2]; p = strstr(p + 2, "\r\n")) {
        const char *l = p + 2;
        if (!strncasecmp(l, name, n) && l[n] == ':') {
            l += n + 1;
            while (*l == ' ' || *l == '\t') l++;
            return l;
        }
    }
    return 0;
}
int http_header_copy(const char *name, char *dst, int max)
{
    const char *v = http_header(name);
    int i = 0;
    while (v && v[i] && v[i] != '\r' && v[i] != '\n' && i + 1 < max) { dst[i] = v[i]; i++; }
    if (max > 0) dst[i] = 0;
    return i;
}

/* THE REQUEST GOES AS THERE IS ROOM FOR IT: with a CDN's signed address it is 2-3 KB, more
 * than one write takes (TLS's 4 KB of plain text, the monitor's 4 KB ring) */
static void send_more(void)
{
    if (h.req_sent < h.req_len) {
        const int w = conn_write(h.req + h.req_sent, h.req_len - h.req_sent);
        if (w > 0) { h.req_sent += w; h.since_us = uvm2_now_us(); }
    }
}
static void send_request(void)
{
    char range[48] = "";
    if (h.from) snprintf(range, sizeof range, "Range: bytes=%lu-\r\n", (unsigned long)h.from);
    const int n = snprintf(h.req, sizeof h.req,
        "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: PiTrex/1.0\r\nAccept: */*\r\n%s%s"
        "Connection: close\r\n\r\n",
        h.path, h.host, range, h.icy ? "Icy-MetaData: 1\r\n" : "");
    if (n >= (int)sizeof h.req) { failed("ADDRESS TOO LONG"); return; }
    h.req_len = n; h.req_sent = 0;
    h.since_us = uvm2_now_us();
    send_more();
    say("ASKING");
}

static void headers_done(void)
{
    if (!strncmp(h.header, "HTTP/", 5)) { const char *sp = strchr(h.header, ' '); h.status = sp ? atoi(sp + 1) : 0; }
    else if (!strncmp(h.header, "ICY ", 4)) h.status = atoi(h.header + 4);
    if (h.status >= 300 && h.status < 400) {
        static char where[HTTP_URL_MAX];
        http_header_copy("location", where, sizeof where);
        if (!where[0]) { failed("REDIRECTED NOWHERE"); return; }
        if (++h.redirects > HTTP_REDIRECTS) { failed("TOO MANY REDIRECTS"); return; }
        if (where[0] == '/' && where[1] == '/') {               /* "//host/path": the same scheme */
            static char rel[HTTP_URL_MAX]; snprintf(rel, sizeof rel, "%s", where);
            snprintf(where, sizeof where, "%s:%s", h.tls ? "https" : "http", rel);
        } else if (where[0] == '/') {
            static char rel[HTTP_URL_MAX]; snprintf(rel, sizeof rel, "%s", where);
            snprintf(where, sizeof where, "%s://%s:%u%s", h.tls ? "https" : "http", h.host, h.port, rel);
        }
        netlog("http: %d to %s", h.status, where);
        conn_close();
        start(where);
        return;
    }
    if (h.status != 200 && h.status != 206) {
        char m[32]; snprintf(m, sizeof m, h.status ? "HTTP %d" : "NOT AN HTTP ANSWER", h.status); failed(m); return;
    }
    char v[96];
    h.body_from = 0;
    h.total = 0;
    if (h.status == 206 && http_header_copy("content-range", v, sizeof v)) {      /* "bytes a-b/total" */
        const char *p = v;
        while (*p && (*p < '0' || *p > '9')) p++;
        h.body_from = (uint32_t)strtoul(p, 0, 10);
        const char *slash = strchr(v, '/');
        if (slash && slash[1] != '*') h.total = (uint32_t)strtoul(slash + 1, 0, 10);
    }
    h.body_left = UINT32_MAX;
    if (http_header_copy("content-length", v, sizeof v)) {
        h.body_left = (uint32_t)strtoul(v, 0, 10);
        if (!h.total) h.total = h.body_from + h.body_left;
    }
    h.state = HTTP_BODY;
    h.last_byte_us = uvm2_now_us();
    say("RECEIVING");
}

static void read_header(void)
{
    char tmp[512];
    for (;;) {
        const int room = HEADER_MAX - h.header_len;
        if (room <= 0) { failed("HEADERS TOO LONG"); return; }
        const int n = conn_peek(tmp, room < (int)sizeof tmp ? room : (int)sizeof tmp);
        if (n <= 0) return;
        /* only up to the blank line: what follows is the body */
        int take = n, end = 0;
        for (int i = 0; i < n; i++) {
            h.header[h.header_len + i] = tmp[i];
            const int at = h.header_len + i;
            if (at >= 3 && !memcmp(h.header + at - 3, "\r\n\r\n", 4)) { take = i + 1; end = 1; break; }
        }
        conn_read(tmp, take);
        h.header_len += take;
        h.header[h.header_len] = 0;
        if (end) { headers_done(); return; }
    }
}

int http_poll(void)
{
    const uint32_t now = uvm2_now_us();
    switch (h.state) {
    case HTTP_CONNECTING: {
        const int st = conn_poll();
        if (st == CONN_FAILED) { failed(conn_error()); break; }
        if (st == CONN_EOF) { failed("CLOSED BEFORE ANSWERING"); break; }
        if (st == CONN_OPEN) { send_request(); if (h.state == HTTP_CONNECTING) h.state = HTTP_HEADERS; break; }
        if ((int32_t)(now - h.since_us) > (int32_t)OPEN_US) failed("NO CONNECTION");
        break;
    }
    case HTTP_HEADERS: {
        const int st = conn_poll();
        send_more();
        read_header();
        if (h.state != HTTP_HEADERS) break;
        if (st == CONN_FAILED) { failed(conn_error()); break; }
        if (st == CONN_EOF && !conn_available()) { failed("NO ANSWER"); break; }
        /* SIGNED: `since` may be later than `now` (set during this very call) */
        if ((int32_t)(now - h.since_us) > (int32_t)HEADER_US) failed("NO ANSWER");
        break;
    }
    case HTTP_BODY: {
        /* THE BODY ENDS WHERE ITS LENGTH SAYS, not only where the server closes: a CDN kept
         * the connection open after the last byte, Connection: close or not (2026-12-08) */
        if (!h.body_left) { h.state = HTTP_DONE; conn_close(); break; }
        const int st = conn_poll();
        if (st == CONN_FAILED && !conn_available()) { failed(conn_error()); break; }
        if (st == CONN_EOF && !conn_available()) h.state = HTTP_DONE;
        break;
    }
    default:
        break;
    }
    return h.state;
}

static int body_cap(int n) { return (uint32_t)n > h.body_left ? (int)h.body_left : n; }
int http_available(void) { return h.state == HTTP_BODY || h.state == HTTP_DONE ? body_cap(conn_available()) : 0; }
int http_buffered(void) { return h.state == HTTP_BODY || h.state == HTTP_DONE ? body_cap(conn_buffered()) : 0; }

int http_read(void *dst, int max)
{
    if (h.state != HTTP_BODY && h.state != HTTP_DONE) return 0;
    if (!h.body_left) return 0;
    const int n = conn_read(dst, body_cap(max));
    if (n > 0) {
        h.last_byte_us = uvm2_now_us();
        if (h.body_left != UINT32_MAX) h.body_left -= (uint32_t)n;
        if (!h.body_left) { h.state = HTTP_DONE; conn_close(); }
    }
    return n;
}
