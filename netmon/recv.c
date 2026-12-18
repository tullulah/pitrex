/* recv.c — what tools/wifipush.py sends, taken by the monitor (the protocol is the one in
 * ../wifi/src/load.c). Memory reads and writes are served here, on this core. A received
 * image or file lands in NETMON_RX_BASE, memory no program uses; what is then to be done
 * with it — write it to the card, start it — is core 0's to do and goes out as a request
 * in the table. */
#include <stdint.h>
#include <string.h>
#include "net.h"
#include "netmon.h"
#include "uvm2_pitrex.h"     /* UVM2_PITREX_PERI_BASE */

enum { PORT = 6809, HDR = 16, T_BEGIN = 1, T_DATA = 2, T_RUN = 3, T_PEEK = 4, T_POKE = 5, T_SAVE = 6, T_RELOAD = 7, T_REBOOT = 8, T_LAUNCH = 9,
       T_ACK = 0x81, T_DONE = 0x83, T_PEEKED = 0x84, T_POKED = 0x85, T_SAVED = 0x86, T_REBOOTING = 0x88, T_LAUNCHED = 0x89, PEEK_MAX = 1024,
       PEEK_RAM_END = 0x20000000u,                              /* (a Zero 2's 512 MB) */
       PEEK_PERI = UVM2_PITREX_PERI_BASE,                       /* its peripherals (the Zero's at 0x20000000)... */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
       PEEK_PERI_END = 0x40000100u,                             /* ...then the ARM's local ones (the Zero 2's only) */
#else
       PEEK_PERI_END = UVM2_PITREX_PERI_BASE + 0x01000000u,
#endif
       ST_WAITING = 0, ST_RECEIVING, ST_READY, ST_TOO_BIG, ST_BAD_CRC };

static uint8_t *const s_buf = (uint8_t *)NETMON_RX_BASE;
static uint32_t s_total, s_got, s_crc, s_have, s_status;
static uint32_t s_asked_n, s_asked_kind;
enum { ACK_EVERY = 8 };                         /* pieces taken in order per answer (T_DATA) */
static uint32_t s_unacked;        /* the request in the table that is ours, if any */

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static uint32_t crc32(const uint8_t *p, uint32_t n)
{
    static uint32_t table[256];
    if (!table[1]) for (uint32_t i = 0; i < 256; i++) { uint32_t c = i; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); table[i] = c; }
    uint32_t c = 0xFFFFFFFFu;
    while (n--) c = table[(c ^ *p++) & 0xFFu] ^ (c >> 8);
    return ~c;
}
static void answer(const struct net_peer *to, int type, uint32_t a, uint32_t b)
{
    uint8_t h[HDR] = { 'V', 'X', 'L', '1', (uint8_t)type };
    put32(h + 8, a); put32(h + 12, b);
    net_udp_send(to, PORT, h, HDR);
}
static int whole(void) { return s_have && s_got == s_total && crc32(s_buf, s_total) == s_crc; }
static uint32_t ask(uint32_t kind, const char *path)
{
    struct netmon_table *t = NETMON;
    t->req_kind = kind; t->req_len = s_total; t->req_crc = s_crc;
    memset(t->req_path, 0, sizeof t->req_path);
    if (path) strncpy(t->req_path, path, sizeof t->req_path - 1);
    s_asked_kind = kind;
    return s_asked_n = ++t->req_n;
}

/* THE WHOLE BOARD RESTARTS, from this core: the Pi's watchdog, the way Linux reboots one
 * (bcm2835_wdt). It works whatever core 0 is doing, a hung game included, so a test cycle
 * needs no hand on the power switch.
 *
 * NOT AT ONCE, AND NOT WITH THE CHIP ON. The answer goes first (REBOOT_AFTER_MS, from the
 * network loop: recv_tick). Then the WiFi chip is switched off and its pins let go, as
 * load.c does before it hands the board to another program: a first version that reset with
 * the chip still powered and talking came back to the menu with no network at all
 * (2026-12-09), and a power cycle was needed to get it back. 1/8 s of chip off (the start-up
 * only gives it 50 ms), then the reset: partition 0, the normal boot. */
#define WL_ON_PIN 41
void sdio_gpio_out(int pin, int level);
void sdio_gpio_fn(int pin, uint32_t fn);
static uint32_t s_reboot_at;            /* p9_ms() when to go; 0: not asked */
enum { REBOOT_AFTER_MS = 150, CHIP_OFF_MS = 125 };
static void reboot_now(void)
{
    enum { PASSWORD = 0x5A000000u, RSTC_WRCFG_CLR = 0xFFFFFFCFu, RSTC_FULL_RESET = 0x20u,
           RSTS_PARTITION_CLR = 0xFFFFFAAAu, TICKS = 10u };
    volatile uint32_t *const rstc = (volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x10001Cu);
    volatile uint32_t *const rsts = (volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x100020u);
    volatile uint32_t *const wdog = (volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x100024u);
    volatile uint32_t *const clo  = (volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x003004u);   /* the 1 MHz system timer */
    sdio_gpio_out(WL_ON_PIN, 0);                                        /* the WiFi chip off */
    for (int pin = 34; pin <= 39; pin++) sdio_gpio_fn(pin, 0);          /* its pins: inputs */
#ifdef NETMON_LOCAL
    /* RAM outlives this: the monitor must not look alive to the menu that comes (netmon_client.c) */
    NETMON->magic = 0;
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 1\n\tmcr p15, 0, %1, c7, c10, 4" :: "r"(&NETMON->magic), "r"(0) : "memory");
#endif
    for (const uint32_t t0 = *clo; *clo - t0 < CHIP_OFF_MS * 1000u; ) { }
    *rsts = PASSWORD | (*rsts & RSTS_PARTITION_CLR);
    *wdog = PASSWORD | TICKS;
    *rstc = PASSWORD | (*rstc & RSTC_WRCFG_CLR) | RSTC_FULL_RESET;
    for (;;) { }
}
void recv_tick(uint32_t now_ms)
{
    if (s_reboot_at && (int32_t)(now_ms - s_reboot_at) >= 0) reboot_now();
}

static void on_udp(const struct net_peer *from, unsigned to_port, const uint8_t *d, int len)
{
    struct netmon_table *t = NETMON;
    if (to_port != PORT || len < HDR || memcmp(d, "VXL1", 4)) return;
    const uint32_t a = le32(d + 8), b = le32(d + 12);
    switch (d[4]) {
    case T_PEEK: case T_POKE: {
        static uint8_t out[HDR + PEEK_MAX];
        uint32_t n = d[4] == T_PEEK ? (b > PEEK_MAX ? PEEK_MAX : b) : (uint32_t)(len - HDR);
        /* ONLY WHERE THERE IS SOMETHING: the board's RAM and its peripherals. A read of anywhere
         * else faulted this core, and with it the network and the menu's picture: a script that
         * walked a game's lists while the menu ran followed a word of text as a pointer
         * (0x632E6F6B, the console, 2026-12-08). Such a request is answered with nothing. */
        if (!((a < PEEK_RAM_END && n <= PEEK_RAM_END - a) || (a >= PEEK_PERI && a < PEEK_PERI_END && n <= PEEK_PERI_END - a))) n = 0;
        memset(out, 0, HDR);
        memcpy(out, "VXL1", 4);
        out[4] = d[4] == T_PEEK ? T_PEEKED : T_POKED;
        put32(out + 8, a); put32(out + 12, n);
        if (d[4] == T_PEEK) memcpy(out + HDR, (const void *)(uintptr_t)a, n);
        else memcpy((void *)(uintptr_t)a, d + HDR, n);
        net_udp_send(from, PORT, out, d[4] == T_PEEK ? (int)(HDR + n) : HDR);
        return;
    }
    case T_REBOOT: {
        uint32_t p9_ms(void);
        /* OFF until it brings the board back: with the chip left on it came back to the menu
         * with no network; with the chip off first, to a black screen, hung (2026-12-09).
         * Answered with a = 1: refused. NETMON_REBOOT_TEST turns it on for that work. */
#ifdef NETMON_REBOOT_TEST
        answer(from, T_REBOOTING, 0, 0);
        if (!s_reboot_at) s_reboot_at = p9_ms() + REBOOT_AFTER_MS;
        if (!s_reboot_at) s_reboot_at = 1;
#else
        (void)p9_ms;
        answer(from, T_REBOOTING, 1, 0);
#endif
        return;
    }
    case T_LAUNCH: {    /* a = 1: asked, core 0 has not taken it yet; a = 2: taken, b = 0 it could not */
        const int n = len - HDR;
        char path[sizeof t->req_path];
        if (n <= 0 || n >= (int)sizeof path) return;
        memcpy(path, d + HDR, (size_t)n); path[n] = 0;
        if (s_asked_n && s_asked_kind == NETMON_REQ_LAUNCH && !strcmp(path, t->req_path)) {
            if (t->ack_n == s_asked_n) answer(from, T_LAUNCHED, 2, t->ack_ok);
            else answer(from, T_LAUNCHED, 1, 0);
            return;
        }
        ask(NETMON_REQ_LAUNCH, path);
        answer(from, T_LAUNCHED, 1, 0);
        return;
    }
    case T_RELOAD:      /* (no answer: the network goes down with it) */
        if (!(s_asked_n && s_asked_kind == NETMON_REQ_RELOAD && t->ack_n != s_asked_n)) ask(NETMON_REQ_RELOAD, 0);
        return;
    case T_BEGIN:
        if (s_have && s_total == a && s_crc == b && s_got == 0) break;      /* the same one again */
        s_have = 0; s_asked_n = 0;
        s_total = a; s_got = 0; s_crc = b;
        if (a == 0 || a > NETMON_RX_MAX) { s_status = ST_TOO_BIG; answer(from, T_ACK, 0, ST_TOO_BIG); return; }
        s_have = 1; s_status = ST_RECEIVING;
        break;
    case T_DATA: {
        const uint32_t n = (uint32_t)(len - HDR);
        if (!s_have) { answer(from, T_ACK, 0, ST_WAITING); return; }
        if (a == s_got && n <= s_total - s_got) {
            memcpy(s_buf + s_got, d + HDR, n); s_got += n;
            /* ONE ANSWER IN ACK_EVERY, not one per piece: the sender wants only the latest,
             * and the chip's sending is what stalls under load (2026-12-09: ~390 answers
             * queued at each stall). Out of order, and the last piece, are always answered. */
            if (++s_unacked < ACK_EVERY && s_got != s_total) return;
        }
        s_unacked = 0;
        break;
    }
    case T_RUN:
        if (!s_have || s_got != s_total) { answer(from, T_DONE, ST_RECEIVING, 0); return; }
        if (!whole()) { s_status = ST_BAD_CRC; answer(from, T_DONE, ST_BAD_CRC, 0); return; }
        if (!(s_asked_n && s_asked_kind == NETMON_REQ_RUN)) ask(NETMON_REQ_RUN, 0);
        answer(from, T_DONE, ST_READY, s_crc);
        return;
    case T_SAVE: {
        const int n = len - HDR;
        char path[sizeof t->req_path];
        if (n <= 0 || n >= (int)sizeof path) return;
        if (!whole()) { answer(from, T_SAVED, 0, 0); return; }
        memcpy(path, d + HDR, (size_t)n); path[n] = 0;
        if (s_asked_n && s_asked_kind == NETMON_REQ_SAVE && !strcmp(path, t->req_path)) {
            /* asked again: answered once core 0 has written it (ack_ok: 0, or 1 and the
             * checksum it read back in ack_crc) */
            if (t->ack_n == s_asked_n) answer(from, T_SAVED, t->ack_ok, t->ack_crc);
            return;
        }
        ask(NETMON_REQ_SAVE, path);
        return;
    }
    default:
        return;
    }
    answer(from, T_ACK, s_got, s_status);
}

/* (each time the WiFi side comes up: its state is NOT reset here, so a transfer goes on
 * after the side restarts in the same life; a new life starts it from zero, .bss) */
void recv_init(void)
{
    net_udp_listen(on_udp);
}
