/* host.c — the radio's network and stream checked on this machine (a simulated network), end to end, with the
 * console's code as it is built for it: the monitor's IP stack (wifi/src/net.c) and its
 * connection (netmon/sock.c), core 0's side of it (netmon/netmon_sock.c), and the stream
 * (netaudio/src: http.c over conn.c, stream.c). Around them, made up here: a router that answers ARP and DNS, and a
 * server that sends a real station's recording (headers, ICY titles and all) the way an
 * Icecast server does -- a burst, then at the station's rate -- over a network that loses
 * and reorders packets both ways. The jack is a clock that takes samples at 32 kHz.
 *
 *   host tcp    <recording> <loss %>   the bytes that arrive, compared with the recording
 *   host stream <recording> <loss %> <kbps> <out.raw> [speaker]
 *                                       through a redirect, decoded, played; out.raw is what
 *                                       the jack was given (s16le stereo, 32 kHz)
 *
 * THE FIXED ADDRESSES ARE REAL: the monitor's table and the connection's rings are where they
 * are on the Pi, mapped there (x86_64 only, with a small page zero: Makefile). */
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "net.h"
#include "netmon.h"
#include "netmon_sock.h"
#include "uvm2_jack.h"
#include "stream.h"

void sock_init(void);
void sock_poll(uint32_t now_ms);

/* ── the clock, and what the code under test asks of a system ── */
static uint64_t s_now_us;
/* the console's clock moves between two reads in the same call; one that stood still hid a
 * stall check that went off as soon as the first byte came (2026-12-08) */
static uint32_t s_ticks;
uint32_t uvm2_now_us(void) { return (uint32_t)s_now_us + s_ticks++ / 16u; }
static int s_quiet;
void netlog(const char *fmt, ...)
{
    if (s_quiet) return;
    va_list ap; va_start(ap, fmt);
    printf("[%7.3f] ", (double)s_now_us / 1e6); vprintf(fmt, ap); printf("\n");
    va_end(ap);
}

/* ── the jack: a DAC taking UVM2_JACK_RATE samples a second once it has started ── */
static FILE *s_out;
static uint64_t s_written, s_started_us;
static int s_ahead = UVM2_JACK_RATE / 10;               /* the Bluetooth device's (uvm2_jack_pitrex.c) */
static uint32_t s_starved, s_starved_samples;
static int s_was_empty;
static uint64_t consumed(void)
{
    if (!s_started_us) return 0;
    const uint64_t c = (s_now_us - s_started_us) * UVM2_JACK_RATE / 1000000u;
    return c;
}
static void jack_clock(void)
{   /* what the DAC would have played and did not have: counted, and the clock held there */
    if (!s_started_us) return;
    const uint64_t c = consumed();
    if (c > s_written) {
        if (!s_was_empty) s_starved++;
        s_starved_samples += (uint32_t)(c - s_written);
        s_started_us = s_now_us - s_written * 1000000u / UVM2_JACK_RATE;
        s_was_empty = 1;
    } else s_was_empty = 0;
}
int  uvm2_jack_init(void) { return 1; }
int  uvm2_jack_queued(void) { jack_clock(); return (int)(s_written - consumed()); }
int  uvm2_jack_space(void) { const int q = uvm2_jack_queued(); return q >= s_ahead ? 0 : s_ahead - q; }
void uvm2_jack_write_lr(const int16_t *l, const int16_t *r, int n)
{
    jack_clock();
    for (int i = 0; i < n; i++) { int16_t f[2] = { l[i], r[i] }; fwrite(f, 2, 2, s_out); }
    if (!s_started_us && n) s_started_us = s_now_us;
    s_written += (uint64_t)n;
}

/* ── the made-up network ── */
static const uint8_t ME_MAC[6] = { 2, 0, 0, 0, 0, 0x32 }, ROUTER_MAC[6] = { 2, 0, 0, 0, 0, 1 };
static const uint8_t ME[4] = { 10, 0, 0, 50 }, ROUTER[4] = { 10, 0, 0, 1 };
static const uint8_t REDIRECTOR[4] = { 198, 51, 100, 1 }, STREAMER[4] = { 198, 51, 100, 2 };
static int s_loss;                                       /* percent, each way */
static uint32_t s_seed = 12345;
static uint32_t rnd(void) { s_seed = s_seed * 1103515245u + 12345u; return s_seed >> 8; }
static int lost(void) { return (int)(rnd() % 100u) < s_loss; }

struct frame { uint64_t at; int len; uint8_t d[1514]; };
#define INFLIGHT 4096
static struct frame s_air[INFLIGHT];                     /* to us, each with its time of arrival */
static int s_air_n;
static uint32_t s_sent_to_us, s_lost_to_us, s_lost_from_us;

static void to_us(const uint8_t *f, int len)
{
    if (lost()) { s_lost_to_us++; return; }
    if (s_air_n >= INFLIGHT) { fprintf(stderr, "too much in the air\n"); exit(2); }
    struct frame *a = &s_air[s_air_n++];
    a->at = s_now_us + 15000u + rnd() % 15000u;          /* 15-30 ms: reordered where they cross */
    a->len = len; memcpy(a->d, f, (size_t)len);
    s_sent_to_us++;
}
static void deliver(void)
{
    for (int i = 0; i < s_air_n; ) {
        if (s_air[i].at <= s_now_us) {
            struct frame f = s_air[i];
            s_air[i] = s_air[--s_air_n];
            net_rx(f.d, f.len);
        } else i++;
    }
}

static uint16_t be16(const uint8_t *p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
/* the checksums written again here, not borrowed from the code under test */
static uint16_t fold(uint32_t s) { while (s >> 16) s = (s & 0xFFFFu) + (s >> 16); return (uint16_t)~s; }
static uint32_t sum(const uint8_t *p, int n, uint32_t s) { for (; n > 1; p += 2, n -= 2) s += (uint32_t)(p[0] << 8 | p[1]); if (n) s += (uint32_t)p[0] << 8; return s; }

static void ip_to_us(const uint8_t src[4], int proto, const uint8_t *payload, int len)
{
    uint8_t f[1514];
    memcpy(f, ME_MAC, 6); memcpy(f + 6, ROUTER_MAC, 6); put16(f + 12, 0x0800);
    uint8_t *ip = f + 14;
    memset(ip, 0, 20);
    ip[0] = 0x45; put16(ip + 2, 20 + len); ip[8] = 60; ip[9] = (uint8_t)proto;
    memcpy(ip + 12, src, 4); memcpy(ip + 16, ME, 4);
    put16(ip + 10, fold(sum(ip, 20, 0)));
    memcpy(ip + 20, payload, (size_t)len);
    if (proto == 6) {
        uint8_t *t = ip + 20;
        put16(t + 16, 0);
        uint32_t s = sum(src, 4, 0); s = sum(ME, 4, s); s += 6u + (uint32_t)len;
        put16(t + 16, fold(sum(t, len, s)));
    }
    to_us(f, 14 + 20 + len);
}

/* DNS: two names */
static void dns_answer(const uint8_t *q, int len, uint16_t to_port)
{
    uint8_t a[512];
    char name[128]; int o = 12, n = 0;
    while (o < len && q[o]) { const int l = q[o]; if (n) name[n++] = '.'; memcpy(name + n, q + o + 1, (size_t)l); n += l; o += 1 + l; }
    name[n] = 0; o += 1 + 4;
    const uint8_t *ip = !strcmp(name, "redirect.test") ? REDIRECTOR : !strcmp(name, "stream.test") ? STREAMER : 0;
    memcpy(a, q, (size_t)o);
    a[2] = 0x81; a[3] = ip ? 0x80 : 0x83;                 /* an answer; no such name */
    put16(a + 6, ip ? 1 : 0); put16(a + 8, 0); put16(a + 10, 0);
    if (ip) {                                            /* a CNAME first, then the A, as many servers do */
        a[o] = 0xC0; a[o + 1] = 12; put16(a + o + 2, 5); put16(a + o + 4, 1); put32(a + o + 6, 60); put16(a + o + 10, 2);
        a[o + 12] = 0xC0; a[o + 13] = 12; o += 14;
        a[o] = 0xC0; a[o + 1] = 12; put16(a + o + 2, 1); put16(a + o + 4, 1); put32(a + o + 6, 60); put16(a + o + 10, 4);
        memcpy(a + o + 12, ip, 4); o += 16;
        put16(a + 6, 2);
    }
    uint8_t u[8 + 512];
    put16(u, 53); put16(u + 2, to_port); put16(u + 4, 8 + o); put16(u + 6, 0);
    memcpy(u + 8, a, (size_t)o);
    ip_to_us(ROUTER, 17, u, 8 + o);
}

/* the server: one connection at a time */
static uint8_t *s_content; static long s_content_len;    /* the recording */
static uint32_t s_rate_bps;                              /* its bytes a second, after the burst */
enum { BURST = 65536, SERVER_MSS = 1400, CWND = 24 * 1400, SERVER_RTO_US = 300000 };
static struct {
    int      on, fin_sent, fin_acked;
    uint8_t  ip[4];
    uint16_t port, my_port;
    uint32_t isn, rcv_nxt;
    char     req[2048]; int req_len;
    const uint8_t *data; long len;
    long     base, next;                                  /* acknowledged, sent (offsets into data) */
    uint32_t wnd;
    uint64_t since_us, progress_us, probe_us;
    uint32_t connections, retransmits;
} sv;
static uint8_t s_redirect[256]; static long s_redirect_len;

static void tcp_to_us(int flags, uint32_t seq, const uint8_t *d, int n, int syn_mss)
{
    uint8_t t[24 + 1460];
    const int hl = syn_mss ? 24 : 20;
    put16(t, sv.my_port); put16(t + 2, sv.port); put32(t + 4, seq); put32(t + 8, sv.rcv_nxt);
    t[12] = (uint8_t)(hl / 4 << 4); t[13] = (uint8_t)flags; put16(t + 14, 65535); put16(t + 16, 0); put16(t + 18, 0);
    if (syn_mss) { t[20] = 2; t[21] = 4; put16(t + 22, SERVER_MSS); }
    if (n) memcpy(t + hl, d, (size_t)n);
    ip_to_us(sv.ip, 6, t, hl + n);
}

static void server_rx(const uint8_t src[4], const uint8_t *t, int len)
{
    const int hl = (t[12] >> 4) * 4, flags = t[13];
    const uint32_t seq = be32(t + 4), ack = be32(t + 8);
    if (flags & 4) { sv.on = 0; return; }                /* reset by the client */
    if (flags & 2) {                                     /* a new connection */
        memset(&sv, 0, (size_t)((uint8_t *)&sv.connections - (uint8_t *)&sv));
        sv.on = 1; memcpy(sv.ip, src, 4); sv.port = be16(t); sv.my_port = be16(t + 2);
        sv.isn = rnd(); sv.rcv_nxt = seq + 1u; sv.since_us = sv.progress_us = s_now_us;
        sv.connections++;
        tcp_to_us(0x12, sv.isn, 0, 0, 1);
        return;
    }
    if (!sv.on || be16(t) != sv.port) return;
    if (flags & 16) {
        const long acked = (long)(ack - (sv.isn + 1u));
        if (acked > sv.base && acked <= sv.next + (sv.fin_sent ? 1 : 0)) {
            sv.base = acked > sv.len ? sv.len : acked; sv.progress_us = s_now_us;
            if (sv.fin_sent && acked == sv.len + 1) sv.fin_acked = 1;
        }
        sv.wnd = be16(t + 14);
    }
    const int n = len - hl;
    if (n > 0 && seq == sv.rcv_nxt && !sv.data) {
        memcpy(sv.req + sv.req_len, t + hl, (size_t)n); sv.req_len += n; sv.req[sv.req_len] = 0;
        sv.rcv_nxt += (uint32_t)n;
        if (strstr(sv.req, "\r\n\r\n")) {
            if (!strstr(sv.req, "Icy-MetaData: 1") || !strstr(sv.req, "Host: ")) { fprintf(stderr, "a request without its headers:\n%s", sv.req); exit(2); }
            if (!memcmp(sv.ip, REDIRECTOR, 4)) { sv.data = s_redirect; sv.len = s_redirect_len; }
            else { sv.data = s_content; sv.len = s_content_len; }
            sv.since_us = s_now_us;
        }
    }
    if (n > 0) tcp_to_us(16, sv.isn + 1u + (uint32_t)sv.next, 0, 0, 0);       /* (acknowledged) */
}

static void server_step(void)
{
    if (!sv.on || !sv.data) return;
    if (sv.next > sv.base && s_now_us - sv.progress_us > SERVER_RTO_US) {          /* go back to the first not acknowledged */
        sv.next = sv.base; sv.progress_us = s_now_us; sv.retransmits++;
    }
    const long allowed = BURST + (long)((s_now_us - sv.since_us) * s_rate_bps / 1000000u);
    for (int k = 0; k < 8; k++) {
        const long wnd = sv.wnd < CWND ? sv.wnd : CWND, in_flight = sv.next - sv.base;
        long n = sv.len - sv.next;
        if (n > SERVER_MSS) n = SERVER_MSS;
        if (n > wnd - in_flight) n = wnd - in_flight;
        if (sv.next + n > allowed) n = allowed - sv.next;
        if (n <= 0) {
            /* a closed window: probed every second with one byte, as a server does */
            if (!sv.wnd && sv.next < sv.len && s_now_us - sv.probe_us > 1000000u) {
                sv.probe_us = s_now_us;
                tcp_to_us(0x18, sv.isn + 1u + (uint32_t)sv.next, sv.data + sv.next, 1, 0);
            }
            break;
        }
        tcp_to_us(0x18, sv.isn + 1u + (uint32_t)sv.next, sv.data + sv.next, (int)n, 0);
        sv.next += n;
    }
    if (sv.base == sv.len && !sv.fin_acked && (!sv.fin_sent || s_now_us - sv.progress_us > SERVER_RTO_US)) {
        tcp_to_us(0x11, sv.isn + 1u + (uint32_t)sv.len, 0, 0, 0);
        sv.fin_sent = 1; sv.progress_us = s_now_us;
    }
}

/* what the code under test sends */
static void from_us(const uint8_t *f, int len)
{
    if (lost()) { s_lost_from_us++; return; }
    if (be16(f + 12) == 0x0806) {                        /* ARP: the router answers for itself */
        if (be16(f + 20) == 1 && !memcmp(f + 38, ROUTER, 4)) {
            uint8_t r[42];
            memcpy(r, f + 6, 6); memcpy(r + 6, ROUTER_MAC, 6); put16(r + 12, 0x0806);
            put16(r + 14, 1); put16(r + 16, 0x0800); r[18] = 6; r[19] = 4; put16(r + 20, 2);
            memcpy(r + 22, ROUTER_MAC, 6); memcpy(r + 28, ROUTER, 4); memcpy(r + 32, f + 6, 6); memcpy(r + 38, f + 28, 4);
            to_us(r, 42);
        }
        return;
    }
    const uint8_t *ip = f + 14;
    if (be16(f + 12) != 0x0800 || memcmp(f, ROUTER_MAC, 6)) { fprintf(stderr, "a frame not sent to the router\n"); exit(2); }
    if (fold(sum(ip, 20, 0)) != 0) { fprintf(stderr, "a bad IP checksum\n"); exit(2); }
    const int total = be16(ip + 2);
    if (ip[9] == 17 && !memcmp(ip + 16, ROUTER, 4) && be16(ip + 22) == 53) dns_answer(ip + 28, total - 28, be16(ip + 20));
    else if (ip[9] == 6) {
        const uint8_t *t = ip + 20;
        uint32_t s = sum(ip + 12, 8, 0); s += 6u + (uint32_t)(total - 20);
        if (fold(sum(t, total - 20, s)) != 0) { fprintf(stderr, "a bad TCP checksum\n"); exit(2); }
        server_rx(ip + 16, t, total - 20);
    }
}

static long read_file(const char *path, uint8_t **out)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    *out = malloc((size_t)n);
    if (fread(*out, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    return n;
}

/* one millisecond of everything: the network, the monitor's loop (every 2 ms, as it runs) */
static void tick(void)
{
    s_now_us += 1000u;
    deliver();
    server_step();
    if ((s_now_us / 1000u) % 2u == 0) { net_poll((uint32_t)(s_now_us / 1000u)); sock_poll((uint32_t)(s_now_us / 1000u)); }
}

/* ── the resampler alone, with pure tones: in the band heard, how loud and how clean (a sine
 * fitted at the tone's frequency, and what is left); above it, how much of a tone that would
 * fold down into the band is left (it comes out at OUT_RATE - f) ── */
int stream_test_resample(const int16_t *in, int frames, int hz, int16_t *out, int max);
static int tones(void)
{
    static int16_t in[48000 * 2], out[32000 * 3];
    static const struct { int hz, f; } t[] = { { 44100, 100 }, { 44100, 1000 }, { 44100, 5000 }, { 44100, 10000 }, { 44100, 13000 },
                                                { 44100, 14000 }, { 44100, 18000 }, { 44100, 20000 }, { 48000, 1000 }, { 48000, 12000 },
                                                { 22050, 1000 }, { 22050, 9000 } };
    int bad = 0;
    for (unsigned k = 0; k < sizeof t / sizeof t[0]; k++) {
        const int hz = t[k].hz, f = t[k].f, frames = hz * 2;
        for (int i = 0; i < frames; i++) in[i] = (int16_t)lrint(16000.0 * sin(2 * M_PI * f * i / hz));
        const int n = stream_test_resample(in, frames, hz, out, (int)(sizeof out / sizeof out[0]));
        const double g = f < UVM2_JACK_RATE / 2 ? f : UVM2_JACK_RATE - f;    /* where it comes out */
        double cs = 0, ss = 0, e = 0, p = 0;
        const int from = 4000, to = n - 1000;                            /* (away from the start) */
        for (int i = from; i < to; i++) { const double w = 2 * M_PI * g * i / UVM2_JACK_RATE; cs += out[i] * cos(w); ss += out[i] * sin(w); p += (double)out[i] * out[i]; }
        const double a = 2 * sqrt(cs * cs + ss * ss) / (to - from), ph = atan2(cs, ss);
        for (int i = from; i < to; i++) { const double d = out[i] - a * sin(2 * M_PI * g * i / UVM2_JACK_RATE + ph); e += d * d; }
        const double gain = 20 * log10(a / 16000.0), snr = 10 * log10(p / (e > 1e-9 ? e : 1e-9));
        const int heard = f <= 0.45 * (hz < UVM2_JACK_RATE ? hz : UVM2_JACK_RATE) * 0.93;          /* well inside the band */
        const int ok = heard ? gain > -0.5 && gain < 0.5 && snr > 60 : (f > UVM2_JACK_RATE / 2 ? gain < -60 : 1);
        bad += !ok;
        printf("tones: %5d Hz at %5d -> %5.0f Hz: %7.2f dB, %5.1f dB clean  %s\n", f, hz, g, gain, snr, ok ? "" : "BAD");
    }
    return bad != 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "tones")) return tones();
    if (argc < 4) { fprintf(stderr, "host tcp|stream <recording> <loss %%> [kbps out.raw [speaker]]\n"); return 2; }
    /* ASKED FOR, NOT FORCED: MAP_FIXED replaced whatever Rosetta had there, and now and then
     * the process hung before main had done anything (twice, 2026-12-08) */
    void *at = mmap((void *)NETMON_BASE, 0x2000000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (at != (void *)NETMON_BASE) {                     /* taken this time: each start lays memory out anew */
        const int tries = getenv("HOST_TRIES") ? atoi(getenv("HOST_TRIES")) : 0;
        if (tries >= 20) { fprintf(stderr, "the monitor's addresses are taken (%p)\n", at); return 2; }
        char n[16]; snprintf(n, sizeof n, "%d", tries + 1); setenv("HOST_TRIES", n, 1);
        execv(argv[0], argv);
        perror("execv"); return 2;
    }
    s_content_len = read_file(argv[2], &s_content);
    s_loss = atoi(argv[3]);
    s_redirect_len = snprintf((char *)s_redirect, sizeof s_redirect, "HTTP/1.1 302 Found\r\nLocation: http://stream.test:8000/nectarine\r\nContent-Length: 0\r\n\r\n");
    NETMON->magic = NETMON_MAGIC;
    net_init(ME_MAC, from_us);
    net.state = NET_BOUND;                               /* (DHCP is not what is checked here) */
    memcpy(net.ip, ME, 4); memcpy(net.gw, ROUTER, 4); memcpy(net.dns, ROUTER, 4);
    memcpy(net.mask, (uint8_t[]){ 255, 255, 255, 0 }, 4);
    sock_init();

    if (!strcmp(argv[1], "tcp")) {
        s_rate_bps = 2000000;                            /* as fast as the window lets it */
        s_redirect_len = 0;
        if (!nsock_open("stream.test", 8000)) { fprintf(stderr, "not served\n"); return 1; }
        static uint8_t got[64 << 20]; long n = 0; int wrote = 0;
        const uint64_t limit_us = getenv("HOST_SECONDS") ? (uint64_t)atoi(getenv("HOST_SECONDS")) * 1000000u : 600000000u;
        while (s_now_us < limit_us) {
            tick();
            if (getenv("HOST_TRACE") && s_now_us % 1000000u == 0)
                printf("[%3us] state %d got %ld avail %d server base %ld next %ld wnd %u on %d data %d air %d\n", (unsigned)(s_now_us / 1000000u),
                       nsock_state(), n, nsock_available(), sv.base, sv.next, sv.wnd, sv.on, sv.data != 0, s_air_n);
            if (nsock_state() == NETMON_SOCK_OPEN && !wrote) { const char *rq = "GET / HTTP/1.0\r\nHost: x\r\nIcy-MetaData: 1\r\n\r\n"; wrote = nsock_write(rq, (int)strlen(rq)) > 0; }
            if (rnd() % 3u == 0) n += nsock_read(got + n, (int)(rnd() % 20000u));       /* a reader of its own pace */
            const int st = nsock_state();
            if (st == NETMON_SOCK_FAILED) { printf("FAILED: %s\n", nsock_error()); return 1; }
            if (st == NETMON_SOCK_EOF && !nsock_available()) break;
        }
        const int same = n == s_content_len && !memcmp(got, s_content, (size_t)n);
        printf("tcp: %ld of %ld bytes in %.1f s, %s; to us %u (%u lost), from us %u lost; server went back %u times; "
               "segments %u, out of order %u, sent again %u\n",
               n, s_content_len, (double)s_now_us / 1e6, same ? "THE SAME" : "DIFFERENT", s_sent_to_us, s_lost_to_us, s_lost_from_us,
               sv.retransmits, NETMON_SOCK->rx_segments, NETMON_SOCK->rx_out_of_order, NETMON_SOCK->tx_again);
        return same ? 0 : 1;
    }

    if (argc < 6) { fprintf(stderr, "stream needs <kbps> <out.raw>\n"); return 2; }
    s_rate_bps = (uint32_t)atoi(argv[4]) * 1000u / 8u;
    s_out = fopen(argv[5], "wb");
    if (argc > 6 && !strcmp(argv[6], "speaker")) s_ahead = 2 * UVM2_JACK_RATE / 38;
    stream_play("http://redirect.test/nectarine", 0);
    int last_state = -1, closed = 0;
    while (s_now_us < 120000000u) {
        tick();
        if ((s_now_us / 1000u) % 10u == 0) stream_poll();     /* twice a frame at 50 Hz (radio.c) */
        const int st = stream_state();
        if (st != last_state) { netlog("state %d: %s", st, stream_message()); last_state = st; }
        if (st == STREAM_WAITING && sv.connections >= 2) { closed = 1; break; }   /* the recording played to its end */
    }
    fclose(s_out);
    const double heard = (double)s_written / UVM2_JACK_RATE;
    printf("stream: %.2f s heard of the recording, %u kbps %u Hz, title \"%s\", ended: %s (%s); "
           "the DAC ran dry %u times (%u samples) before the end, radio underruns %u; server went back %u times, connections %u\n",
           heard, stream_kbps(), stream_hz(), stream_title(), closed ? "yes" : "no", stream_message(),
           s_starved, s_starved_samples, stream_underruns(), sv.retransmits, sv.connections);
    return closed && stream_title()[0] ? 0 : 1;
}
