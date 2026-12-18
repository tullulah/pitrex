/* realnet.c — netaudio (conn.c, http.c, stream.c, BearSSL) against REAL servers from this
 * machine: the network monitor's connection (netmon_sock.h's nsock_*) is played here by a
 * socket of the Mac's, with a ring of the console's size in front of it that is read only when
 * there is room (as the monitor's window). What this checks that the simulated network
 * (host.c) cannot: TLS with real certificates, real servers' redirects, ranges, ID3 tags.
 *
 *   realnet get  <url> <out>                 the body, as http.c gives it
 *   realnet feed <url> [n]                   a podcast's feed read as it comes (feed.c): its
 *                                            title, how many episodes, the first n of them
 *   realnet play <url> <out.raw> <script> [live]
 *       plays, and follows the script: comma-separated steps of
 *          N        hear N seconds          +N / -N   move by N seconds
 *          p        pause (a second)        r         resume
 *          @B:MS    start at byte B, said to be at MS (the first step only)
 *       out.raw is what the jack was given (s16le stereo, 32 kHz); and on stdout, for every
 *       piece heard from one place,  "piece <first sample in out.raw> <ms the stream says>"
 *       (place.c finds where each piece really is in the file).
 *
 * The jack takes its samples at SPEED times the real rate (environment; 1 by default), so a
 * file's minutes are heard in less: the server must then send faster too. */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "netmon_sock.h"
#include "uvm2_jack.h"
#include "conn.h"
#include "http.h"
#include "stream.h"
#include "feed.h"

static uint64_t now_real_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u;
}
static uint64_t s_t0;
uint32_t uvm2_now_us(void) { return (uint32_t)(now_real_us() - s_t0); }
void netlog(const char *fmt, ...)
{
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[%7.3f] ", (double)uvm2_now_us() / 1e6); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
    va_end(ap);
}

/* ── the monitor's connection, played by a socket ── */
static struct {
    int fd, state;
    char error[48];
    uint8_t rx[NETMON_SOCK_RX];
    uint32_t rx_w, rx_r;
} k = { .fd = -1 };
static void k_fail(const char *why) { snprintf(k.error, sizeof k.error, "%s", why); k.state = NETMON_SOCK_FAILED; }
int nsock_open(const char *host, unsigned port)
{
    nsock_close();
    k.rx_w = k.rx_r = 0; k.error[0] = 0;
    struct addrinfo hint = { 0 }, *ai;
    hint.ai_family = AF_INET; hint.ai_socktype = SOCK_STREAM;
    char p[8]; snprintf(p, sizeof p, "%u", port);
    if (getaddrinfo(host, p, &hint, &ai)) { k_fail("no such host"); return 1; }
    k.fd = socket(AF_INET, SOCK_STREAM, 0);
    fcntl(k.fd, F_SETFL, O_NONBLOCK);
    if (connect(k.fd, ai->ai_addr, ai->ai_addrlen) && errno != EINPROGRESS) { k_fail("refused"); freeaddrinfo(ai); return 1; }
    freeaddrinfo(ai);
    k.state = NETMON_SOCK_CONNECTING;
    return 1;
}
void nsock_close(void) { if (k.fd >= 0) close(k.fd); k.fd = -1; k.state = NETMON_SOCK_IDLE; }
static void k_poll(void)
{
    if (k.fd < 0) return;
    if (k.state == NETMON_SOCK_CONNECTING) {
        int err = 0; socklen_t l = sizeof err;
        fd_set w; FD_ZERO(&w); FD_SET(k.fd, &w);
        struct timeval tv = { 0, 0 };
        if (select(k.fd + 1, 0, &w, 0, &tv) <= 0) return;
        getsockopt(k.fd, SOL_SOCKET, SO_ERROR, &err, &l);
        if (err) { k_fail("refused"); return; }
        k.state = NETMON_SOCK_OPEN;
    }
    while (k.state == NETMON_SOCK_OPEN) {
        const uint32_t room = NETMON_SOCK_RX - (k.rx_w - k.rx_r);
        if (!room) return;
        const uint32_t at = k.rx_w & (NETMON_SOCK_RX - 1u);
        const uint32_t run = NETMON_SOCK_RX - at < room ? NETMON_SOCK_RX - at : room;
        const ssize_t n = recv(k.fd, k.rx + at, run, 0);
        if (n > 0) { k.rx_w += (uint32_t)n; continue; }
        if (n == 0) { k.state = NETMON_SOCK_EOF; return; }
        if (errno != EAGAIN && errno != EWOULDBLOCK) k_fail("reset");
        return;
    }
}
int nsock_state(void) { k_poll(); return k.state; }
const char *nsock_error(void) { return k.error; }
int nsock_available(void) { k_poll(); return (int)(k.rx_w - k.rx_r); }
int nsock_peek(void *dst, int max)
{
    k_poll();
    int n = (int)(k.rx_w - k.rx_r);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) ((uint8_t *)dst)[i] = k.rx[(k.rx_r + (uint32_t)i) & (NETMON_SOCK_RX - 1u)];
    return n;
}
int nsock_read(void *dst, int max) { const int n = nsock_peek(dst, max); k.rx_r += (uint32_t)n; return n; }
int nsock_write(const void *src, int n)
{
    if (k.state != NETMON_SOCK_OPEN) return 0;
    if (n > 1000) n = 1000;                             /* (less than the monitor's 4 KB ring takes: a request must go in pieces) */
    const ssize_t w = send(k.fd, src, (size_t)n, 0);
    return w > 0 ? (int)w : 0;
}

/* ── the jack: a DAC taking UVM2_JACK_RATE x SPEED samples a second once it has started ── */
static FILE *s_out;
static uint64_t s_written, s_started_us;
static double s_speed = 1.0;
static int s_ahead = UVM2_JACK_RATE / 10;
static uint32_t s_starved;
static uint64_t consumed(void)
{
    if (!s_started_us) return 0;
    return (uint64_t)((double)(uvm2_now_us() - s_started_us) * s_speed * UVM2_JACK_RATE / 1e6);
}
static void jack_clock(void)
{
    if (!s_started_us) return;
    const uint64_t c = consumed();
    if (c > s_written + 64) { s_starved++; s_started_us = uvm2_now_us() - (uint64_t)((double)s_written * 1e6 / UVM2_JACK_RATE / s_speed); }
}
int  uvm2_jack_init(void) { return 1; }
int  uvm2_jack_queued(void) { jack_clock(); const uint64_t c = consumed(); return c >= s_written ? 0 : (int)(s_written - c); }
int  uvm2_jack_space(void) { const int q = uvm2_jack_queued(); return q >= s_ahead ? 0 : s_ahead - q; }
void uvm2_jack_write_lr(const int16_t *l, const int16_t *r, int n)
{
    jack_clock();
    for (int i = 0; i < n; i++) { int16_t f[2] = { l[i], r[i] }; if (s_out) fwrite(f, 2, 2, s_out); }
    if (!s_started_us && n) s_started_us = uvm2_now_us();
    s_written += (uint64_t)n;
}

static void tick(void)
{
    stream_poll();
    usleep(2000);
}

static int get(const char *url, const char *out)
{
    FILE *f = fopen(out, "wb");
    const struct http_request r = { url, 0, 0 };
    http_get(&r);
    uint64_t bytes = 0;
    for (;;) {
        const int st = http_poll();
        uint8_t b[16384];
        int n;
        while ((n = http_read(b, sizeof b)) > 0) { fwrite(b, 1, (size_t)n, f); bytes += (uint64_t)n; }
        if (st == HTTP_FAILED) { fprintf(stderr, "get: %s\n", http_message()); return 1; }
        if (st == HTTP_DONE && !http_available()) break;
        usleep(1000);
    }
    fclose(f);
    printf("get: %llu bytes, %s, status %d, total %lu, from %s\n", (unsigned long long)bytes,
           conn_is_tls() ? "TLS" : "plain", http_status(), (unsigned long)http_total(), http_url());
    return 0;
}

static struct feed s_feed;
static int feed(const char *url, int show)
{
    const struct http_request r = { url, 0, 0 };
    feed_begin(&s_feed);
    http_get(&r);
    const uint64_t t0 = now_real_us();
    for (;;) {
        const int st = http_poll();
        char b[4096];
        int n;
        while ((n = http_read(b, sizeof b)) > 0 && !feed_full(&s_feed)) feed_put(&s_feed, b, n);
        if (feed_full(&s_feed)) { http_close(); break; }
        if (st == HTTP_FAILED) { printf("feed: %s\n", http_message()); return 1; }
        if (st == HTTP_DONE && !http_available()) break;
        if (getenv("TRACE")) { static uint64_t last; if (now_real_us() - last > 1000000) { last = now_real_us(); fprintf(stderr, "trace: http %d conn %d sock %d avail %d status %d read %lu\n", st, conn_state(), nsock_state(), http_available(), http_status(), (unsigned long)s_feed.read); } }
        usleep(1000);
    }
    int mp3 = 0, timed = 0;
    for (int i = 0; i < s_feed.items; i++) {
        mp3 += !s_feed.item[i].type[0] || strstr(s_feed.item[i].type, "mpeg") || strstr(s_feed.item[i].type, "mp3");
        timed += s_feed.item[i].seconds > 0;
    }
    printf("feed: \"%s\": %d episodes%s, %d MP3, %d with a duration; %lu bytes read in %.1f s\n", s_feed.title, s_feed.items,
           feed_full(&s_feed) ? " (full: the rest left unread)" : "", mp3, timed, (unsigned long)s_feed.read, (now_real_us() - t0) / 1e6);
    for (int i = 0; i < show && i < s_feed.items; i++)
        printf("  %-11s %5u s %9lu B  %-14s %s\n    %s\n", s_feed.item[i].date, (unsigned)s_feed.item[i].seconds,
               (unsigned long)s_feed.item[i].bytes, s_feed.item[i].type, s_feed.item[i].title, s_feed.item[i].url);
    return s_feed.items ? 0 : 1;
}

/* hear `s` seconds of the stream, as the jack takes them */
static int hear(double s)
{
    const uint64_t until = s_written + (uint64_t)(s * UVM2_JACK_RATE);
    const uint64_t give_up = now_real_us() + (uint64_t)(60e6 + s * 1e6 / s_speed * 3);
    while (s_written < until) {                         /* (what was GIVEN to the jack: its clock runs on when it starves) */
        tick();
        if (stream_state() == STREAM_ENDED) return 1;
        if (now_real_us() > give_up) { fprintf(stderr, "realnet: no progress (%s)\n", stream_message()); return 0; }
    }
    return 1;
}

static void piece(void)
{   /* the next sample written starts a piece from one place */
    printf("piece %llu %lu\n", (unsigned long long)s_written, (unsigned long)stream_position_ms());
    fflush(stdout);
}

static int play(const char *url, const char *out, const char *script, int live)
{
    s_out = fopen(out, "wb");
    char steps[512]; snprintf(steps, sizeof steps, "%s", script);
    struct stream_start at = { live, 0, 0, 0 };
    char *save = 0, *st = strtok_r(steps, ",", &save);
    if (st && st[0] == '@') { at.byte = (uint32_t)strtoul(st + 1, 0, 10); at.ms = (uint32_t)strtoul(strchr(st, ':') + 1, 0, 10); st = strtok_r(0, ",", &save); }
    stream_play(url, live ? 0 : &at);
    /* the first piece starts with the first sample */
    printf("piece 0 %lu\n", (unsigned long)at.ms);
    int ok = 1;
    for (; st && ok; st = strtok_r(0, ",", &save)) {
        if (st[0] == 'p') {
            stream_pause();
            for (int i = 0; i < 500; i++) tick();       /* (a second paused) */
        } else if (st[0] == 'r') {
            stream_resume();
            piece();                                    /* (what is written from now on is from the new place) */
        } else if (st[0] == '+' || st[0] == '-') {
            while (!stream_kbps()) tick();
            const int32_t ms = (int32_t)(atof(st) * 1000);
            stream_seek(ms);
            piece();                                    /* (what is written from now on is from the new place) */
        } else {
            ok = hear(atof(st));
        }
    }
    fprintf(stderr, "realnet: %s, %d kbps %d Hz, %s; position %lu ms of %lu, underruns %u, the DAC ran dry %u times\n",
            ok ? "done" : "STUCK", stream_kbps(), stream_hz(), stream_message(),
            (unsigned long)stream_position_ms(), (unsigned long)stream_duration_ms(), stream_underruns(), s_starved);
    stream_stop();
    fclose(s_out);
    return ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    s_t0 = now_real_us();
    if (getenv("SPEED")) s_speed = atof(getenv("SPEED"));
    setvbuf(stdout, 0, _IOLBF, 0);
    if (argc == 4 && !strcmp(argv[1], "get")) return get(argv[2], argv[3]);
    if ((argc == 3 || argc == 4) && !strcmp(argv[1], "feed")) return feed(argv[2], argc == 4 ? atoi(argv[3]) : 3);
    if ((argc == 5 || argc == 6) && !strcmp(argv[1], "play")) return play(argv[2], argv[3], argv[4], argc == 6);
    fprintf(stderr, "realnet get <url> <out> | feed <url> [n] | play <url> <out.raw> <script> [live]\n");
    return 2;
}
