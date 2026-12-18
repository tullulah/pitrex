/* conn.c — see conn.h. */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "conn.h"
#include "netmon_sock.h"
#include "bearssl.h"

uint32_t uvm2_now_us(void);
void netlog(const char *fmt, ...);
extern const br_x509_trust_anchor netaudio_tas[];
extern const size_t netaudio_tas_num;

enum { PLAIN_RING = 32768,          /* deciphered, waiting to be read; a power of two */
       TX_MAX = 4096 };             /* plain text to send (a request: http.c sends the rest when this has gone) */

static struct {
    int tls, state;
    char host[NETMON_SOCK_HOST];
    char error[64];
    /* TLS */
    br_ssl_client_context cc;
    br_x509_minimal_context xc;
    uint8_t io[BR_SSL_BUFSIZE_BIDI];
    uint8_t ring[PLAIN_RING];
    uint32_t ring_w, ring_r;
    uint8_t tx[TX_MAX];
    int tx_len;
    int started, entropy;
} c;

static void fail(const char *why)
{
    snprintf(c.error, sizeof c.error, "%s", why);
    c.state = CONN_FAILED;
    netlog("conn: %s: %s", c.host, why);
}

/* ── the build's date, for the certificates ── */
unsigned conn_build_days(void)
{
    static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char *d = __DATE__;                           /* "Mmm dd yyyy" */
    int m = 0;
    for (int i = 0; i < 12; i++) if (!memcmp(d, months + 3 * i, 3)) m = i + 1;
    const int day = (d[4] == ' ' ? 0 : d[4] - '0') * 10 + (d[5] - '0');
    int y = (d[7] - '0') * 1000 + (d[8] - '0') * 100 + (d[9] - '0') * 10 + (d[10] - '0');
    /* days from 1 March of year 0, then moved to 1 January (the civil-from-days inverse) */
    y -= m <= 2;
    const int era = y / 400, yoe = y - era * 400;
    const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (unsigned)(era * 146097 + doe + 60);         /* (+60: 1 March of year 0 is day 60 of BearSSL's count) */
}

/* A CERTIFICATE IS REFUSED ONLY IF IT EXPIRED BEFORE THIS IMAGE WAS BUILT. There is no clock
 * that knows the date here: the build's own is the only date that is certainly past. A
 * certificate not valid yet by that date is fine (it was issued since), one that expired
 * after it is taken too (it cannot be told from a date that is simply later). */
static int check_time(void *ctx, uint32_t nb_days, uint32_t nb_secs, uint32_t na_days, uint32_t na_secs)
{
    (void)ctx; (void)nb_days; (void)nb_secs; (void)na_secs;
    return na_days < conn_build_days() ? 1 : 0;
}

/* ── randomness ── */
#ifdef NETAUDIO_HOST
#include <stdlib.h>
static int entropy(uint8_t *dst, int n) { arc4random_buf(dst, (size_t)n); return 1; }
#else
/* THE SOC'S GENERATOR (BCM2835/7 "RNG"; the registers as Linux's bcm2835-rng driver uses
 * them): started once with its warm-up count, then a word whenever the status says one is
 * ready. The system timer's low bits go in with each word. */
#include "uvm2_pitrex.h"
#define RNG_BASE    (UVM2_PITREX_PERI_BASE + 0x104000u)     /* (the first Zero's peripherals are elsewhere) */
#define RNG_CTRL    (*(volatile uint32_t *)(RNG_BASE + 0x00))
#define RNG_STATUS  (*(volatile uint32_t *)(RNG_BASE + 0x04))
#define RNG_DATA    (*(volatile uint32_t *)(RNG_BASE + 0x08))
#define RNG_MASK    (*(volatile uint32_t *)(RNG_BASE + 0x10))
static int entropy(uint8_t *dst, int n)
{
    if (!(RNG_CTRL & 1u)) {
        RNG_STATUS = 0x40000u;                          /* the warm-up: the first words are thrown away */
        RNG_MASK |= 1u;                                 /* (no interrupt) */
        RNG_CTRL |= 1u;
    }
    for (int i = 0; i < n; i += 4) {
        const uint32_t t0 = uvm2_now_us();
        while (!(RNG_STATUS >> 24))
            if ((uint32_t)(uvm2_now_us() - t0) > 200000u) return 0;   /* it does not answer */
        uint32_t w = RNG_DATA ^ (uvm2_now_us() * 2654435761u);
        for (int k = 0; k < 4 && i + k < n; k++) dst[i + k] = (uint8_t)(w >> (8 * k));
    }
    return 1;
}
#endif

/* ── the connection ── */
int conn_open(const char *host, unsigned port, int tls)
{
    conn_close();
    snprintf(c.host, sizeof c.host, "%s", host);
    c.error[0] = 0;
    c.tls = tls;
    c.ring_w = c.ring_r = 0;
    c.tx_len = 0;
    c.started = 0;
    if (!nsock_open(host, port)) { fail("NO NETWORK MONITOR"); return 0; }
    c.state = CONN_OPENING;
    return 1;
}

void conn_close(void)
{
    if (c.state != CONN_IDLE) nsock_close();
    c.state = CONN_IDLE;
}

int conn_is_tls(void) { return c.tls; }
const char *conn_error(void) { return c.error; }
int conn_state(void) { return c.state; }

static void tls_start(void)
{
    br_ssl_client_init_full(&c.cc, &c.xc, netaudio_tas, netaudio_tas_num);
    br_x509_minimal_set_time_callback(&c.xc, 0, check_time);
    br_ssl_engine_set_buffer(&c.cc.eng, c.io, sizeof c.io, 1);
    uint8_t seed[32];
    if (!entropy(seed, sizeof seed)) { fail("NO RANDOMNESS FOR TLS"); return; }
    br_ssl_engine_inject_entropy(&c.cc.eng, seed, sizeof seed);
    memset(seed, 0, sizeof seed);
    if (!br_ssl_client_reset(&c.cc, c.host, 0)) { fail("TLS WOULD NOT START"); return; }
    c.started = 1;
}

static void tls_failed(int err)
{
    char m[64];
    switch (err) {
    case BR_ERR_X509_NOT_TRUSTED:     snprintf(m, sizeof m, "CERTIFICATE NOT TRUSTED"); break;
    case BR_ERR_X509_BAD_SERVER_NAME: snprintf(m, sizeof m, "CERTIFICATE FOR ANOTHER NAME"); break;
    case BR_ERR_X509_EXPIRED:         snprintf(m, sizeof m, "CERTIFICATE EXPIRED"); break;
    case BR_ERR_UNSUPPORTED_VERSION:
    case BR_ERR_BAD_VERSION:          snprintf(m, sizeof m, "THE SERVER WANTS ANOTHER TLS"); break;
    default:
        if (err >= BR_ERR_SEND_FATAL_ALERT) snprintf(m, sizeof m, "TLS: WE SENT ALERT %d", err - BR_ERR_SEND_FATAL_ALERT);
        else if (err >= BR_ERR_RECV_FATAL_ALERT) snprintf(m, sizeof m, "TLS: SERVER SENT ALERT %d", err - BR_ERR_RECV_FATAL_ALERT);
        else snprintf(m, sizeof m, "TLS ERROR %d", err);
    }
    fail(m);
}

static uint32_t ring_fill(void) { return c.ring_w - c.ring_r; }

/* Everything the engine can do now: records out to the socket, records in from it,
 * deciphered bytes into the ring, the request into the engine. */
static void tls_pump(void)
{
    br_ssl_engine_context *e = &c.cc.eng;
    const int sock = nsock_state();
    for (int rounds = 0; rounds < 64; rounds++) {
        const unsigned st = br_ssl_engine_current_state(e);
        if (st & BR_SSL_CLOSED) {
            const int err = br_ssl_engine_last_error(e);
            if (err == BR_ERR_OK) { if (c.state != CONN_FAILED) c.state = CONN_EOF; }
            else if (err == BR_ERR_IO && c.state == CONN_OPEN) c.state = CONN_EOF;     /* (closed without a word: the TCP end is the end) */
            else tls_failed(err);
            return;
        }
        int moved = 0;
        size_t len;
        if (st & BR_SSL_SENDREC) {
            uint8_t *b = br_ssl_engine_sendrec_buf(e, &len);
            const int w = nsock_write(b, (int)len);
            if (w > 0) { br_ssl_engine_sendrec_ack(e, (size_t)w); moved = 1; }
        }
        if (st & BR_SSL_RECVAPP) {
            uint8_t *b = br_ssl_engine_recvapp_buf(e, &len);
            uint32_t room = PLAIN_RING - ring_fill();
            if (room > len) room = (uint32_t)len;
            for (uint32_t i = 0; i < room; i++) c.ring[(c.ring_w + i) & (PLAIN_RING - 1u)] = b[i];
            if (room) { c.ring_w += room; br_ssl_engine_recvapp_ack(e, room); moved = 1; }
        }
        if (st & BR_SSL_RECVREC) {
            uint8_t *b = br_ssl_engine_recvrec_buf(e, &len);
            const int r = nsock_read(b, (int)len);
            if (r > 0) { br_ssl_engine_recvrec_ack(e, (size_t)r); moved = 1; }
            else if (sock == NETMON_SOCK_EOF || sock == NETMON_SOCK_FAILED) {
                /* the TCP connection ended under a record still wanted: after the handshake it is
                 * the end (a server may close without TLS's own word for it); before, a failure */
                if (c.state == CONN_OPEN || c.state == CONN_EOF) c.state = CONN_EOF;
                else if (sock == NETMON_SOCK_FAILED) fail(nsock_error());
                else fail("CLOSED DURING THE HANDSHAKE");
                return;
            }
        }
        if ((st & BR_SSL_SENDAPP) && c.state == CONN_OPENING) c.state = CONN_OPEN;
        if ((st & BR_SSL_SENDAPP) && c.tx_len) {
            uint8_t *b = br_ssl_engine_sendapp_buf(e, &len);
            const size_t n = len < (size_t)c.tx_len ? len : (size_t)c.tx_len;
            memcpy(b, c.tx, n);
            br_ssl_engine_sendapp_ack(e, n);
            memmove(c.tx, c.tx + n, (size_t)c.tx_len - n);
            c.tx_len -= (int)n;
            if (!c.tx_len) br_ssl_engine_flush(e, 0);
            moved = 1;
        }
        if (!moved) {
            /* THE SOCKET IS OVER AND NOTHING MOVED: the end, whatever the engine still wants.
             * A server that sends TLS's close and closes its socket leaves BearSSL wanting to
             * answer with its own close (SENDREC), and so never asking for the records it
             * would find missing: it waited for ever (rss.libsyn.com, 2026-12-08). */
            if ((sock == NETMON_SOCK_EOF || sock == NETMON_SOCK_FAILED) && !nsock_available()) {
                if (c.state == CONN_OPEN || c.state == CONN_EOF) c.state = CONN_EOF;
                else if (sock == NETMON_SOCK_FAILED) fail(nsock_error());
                else fail("CLOSED DURING THE HANDSHAKE");
            }
            return;
        }
    }
}

int conn_poll(void)
{
    if (c.state == CONN_IDLE || c.state == CONN_FAILED) return c.state;
    const int sock = nsock_state();
    if (!c.tls) {
        switch (sock) {
        case NETMON_SOCK_OPEN:   c.state = CONN_OPEN; break;
        case NETMON_SOCK_EOF:    c.state = CONN_EOF; break;
        case NETMON_SOCK_FAILED: fail(nsock_error()); break;
        default:                 break;
        }
        return c.state;
    }
    if (!c.started) {
        if (sock == NETMON_SOCK_FAILED) { fail(nsock_error()); return c.state; }
        if (sock == NETMON_SOCK_EOF) { fail("CLOSED BEFORE THE HANDSHAKE"); return c.state; }
        if (sock != NETMON_SOCK_OPEN) return c.state;
        tls_start();
        if (c.state == CONN_FAILED) return c.state;
    }
    tls_pump();
    return c.state;
}

int conn_available(void) { return c.tls ? (int)ring_fill() : nsock_available(); }
int conn_buffered(void) { return c.tls ? (int)ring_fill() + nsock_available() : nsock_available(); }

int conn_peek(void *dst, int max)
{
    if (!c.tls) return nsock_peek(dst, max);
    int n = (int)ring_fill();
    if (n > max) n = max;
    for (int i = 0; i < n; i++) ((uint8_t *)dst)[i] = c.ring[(c.ring_r + (uint32_t)i) & (PLAIN_RING - 1u)];
    return n;
}

int conn_read(void *dst, int max)
{
    if (!c.tls) return nsock_read(dst, max);
    const int n = conn_peek(dst, max);
    c.ring_r += (uint32_t)n;
    if (n) tls_pump();                                  /* (room in the ring: the engine may hand over more) */
    return n;
}

int conn_write(const void *src, int n)
{
    if (c.state != CONN_OPEN || n <= 0) return 0;
    if (!c.tls) return nsock_write(src, n);
    if (n > TX_MAX - c.tx_len) n = TX_MAX - c.tx_len;
    memcpy(c.tx + c.tx_len, src, (size_t)n);
    c.tx_len += n;
    tls_pump();
    return n;
}
