/* netsvc.c — see netsvc.h. The same steps as WiFi Load's (scan_main.c), without a screen. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sdio.h"
#include "p9compat.h"
#include "net.h"
#include "netsvc.h"
/* NETMON: this file built into the resident monitor (hardware/pitrex/netmon), where it runs
 * on core 2 and has no card and no program around it: what it needs comes in its table,
 * and what it cannot do itself goes out as a request (netmon.h). */
#ifdef NETMON
#include "netmon.h"
#include "uvm2_pitrex_sound.h"
void recv_init(void);               /* the monitor's receiver (netmon/recv.c) */
void sock_init(void);               /* a connection for the program on core 0 (netmon/sock.c) */
void sock_poll(uint32_t now_ms);
void recv_tick(uint32_t now_ms);    /* ../../netmon/recv.c: a restart asked over the network, once its answer is out */
void bt_worker(void *arg);          /* the chip's Bluetooth side (netmon/bt.c) */
#else
#include "uvm2_sd.h"
#include "load.h"
#include "sdmux.h"
#endif

uint32_t uvm2_now_us(void);
void p9_wifi_join(Ether *edev, char *ssid, uchar *pass, int passlen, int wsec, int wpaauth);
void p9_wifi_rejoin(Ether *edev);

#define WL_ON_PIN   41
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define BT_ON_PIN   42      /* the Zero 2 W */
#else
#define BT_ON_PIN   45      /* the Zero W (Raspberry Pi's device tree: bcm2708-rpi-bt.dtsi, shutdown-gpios) */
#endif
#define FSEL_OUTPUT 1u
#define SSID_MAX    32
#define PASS_MAX    64
#define CFG_MAX     512
#define LOG_RING    16384u          /* a power of two */
#define LOG_PIECE   1200            /* bytes of log per datagram */
enum { SEC_OPEN, SEC_WEP, SEC_WPA, SEC_WPA2 };
enum { EV_DEAUTH = 5, EV_DEAUTH_IND = 6, EV_DISASSOC = 11, EV_DISASSOC_IND = 12, EV_LINK = 16, EV_PSK_SUP = 46, EV_MAX = 48, PSK_SUP_KEYED = 6,
       LINK_FLAG_UP = 1 };
/* set by the driver's events once the network is up: the access point threw us out, or the
 * link went down (out of range, the router restarted, the other radio took the antenna) */
static volatile int s_link_lost;

struct netsvc_state netsvc;

/* the chip's firmware by board: the Zero 2 W's 43436, the Zero W's 43430 rev 1 (wifiprobe) */
/* ...and the other one's, which the driver asks for when the chip says it is that one (a
 * Zero 2 W with a 43430 rev 1, 2026-12-21: netmon.h, file_alt). The board's own three first. */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define FW_CHIP     "brcmfmac43436-sdio"
#define FW_CHIP_ALT "brcmfmac43430-sdio"
#else
#define FW_CHIP     "brcmfmac43430-sdio"
#define FW_CHIP_ALT "brcmfmac43436-sdio"
#endif
#define FW_OWN 3
static struct { const char *name; uchar *data; ulong len; } s_fw[] = {
    { FW_CHIP ".bin", 0, 0 }, { FW_CHIP ".txt", 0, 0 }, { FW_CHIP ".clm_blob", 0, 0 },
    { FW_CHIP_ALT ".bin", 0, 0 }, { FW_CHIP_ALT ".txt", 0, 0 }, { FW_CHIP_ALT ".clm_blob", 0, 0 },
};
static uchar  s_ssid[SSID_MAX + 1], s_pass[PASS_MAX];
static int    s_ssid_len = -1, s_pass_len = -1;
static char   s_cc[3];
static int    s_seen, s_sec, s_rssi, s_scans, s_failed;
static Ether *s_edev;
static void (*s_progress)(const char *);
static struct { uchar seen; long status; } s_ev[EV_MAX];

/* ── the log ────────────────────────────────────────────────────────────────────────── */
#ifdef NETMON
/* (shim.c's: not the WiFi side's, so what was said just before it restarts is still sent) */
extern char     netmon_ring[LOG_RING];
extern uint32_t netmon_ring_w, netmon_ring_r;
#define s_ring   netmon_ring
#define s_ring_w netmon_ring_w
#define s_ring_r netmon_ring_r
#else
static char     s_ring[LOG_RING];
static uint32_t s_ring_w, s_ring_r;
#endif

void netlog(const char *fmt, ...)
{
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    if (n == 0 || line[n - 1] != '\n') line[n++] = '\n';
    for (int i = 0; i < n; i++) {
        if (s_ring_w - s_ring_r >= LOG_RING) { s_ring_r++; netsvc.log_lost++; }
        s_ring[s_ring_w++ & (LOG_RING - 1u)] = line[i];
    }
}

static void log_flush(void)
{
    static const struct net_peer everyone = { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF }, { 255, 255, 255, 255 }, NETLOG_PORT };
    static uint8_t piece[LOG_PIECE];
    while (s_ring_r != s_ring_w) {
        int n = 0;
        for (uint32_t r = s_ring_r; r != s_ring_w && n < LOG_PIECE; r++) piece[n++] = (uint8_t)s_ring[r & (LOG_RING - 1u)];
        if (!net_udp_send(&everyone, NETLOG_PORT, piece, n)) return;     /* the queue is full: next turn */
        s_ring_r += (uint32_t)n;
    }
#ifdef NETMON
    /* and the program's lines, from the table's ring (core 0 writes, this core reads) */
    for (;;) {
        const uint32_t w = NETMON->log_w;
        uint32_t r = NETMON->log_r;
        int n = 0;
        if (w - r > NETMON_LOG_RING) r = w - NETMON_LOG_RING;           /* the writer lapped: the oldest are gone */
        if (r == w) break;
        for (; r != w && n < LOG_PIECE; r++) piece[n++] = (uint8_t)NETMON->log[r & (NETMON_LOG_RING - 1u)];
        if (!net_udp_send(&everyone, NETLOG_PORT, piece, n)) return;
        NETMON->log_r = r;
    }
#endif
}

/* ── what the driver's layer tells us ───────────────────────────────────────────────── */
static void stage(const char *what, const char *detail)
{
    snprintf(netsvc.stage, sizeof netsvc.stage, "%s %s", what, detail);
#ifdef NETMON
    memcpy(NETMON->stage, netsvc.stage, sizeof NETMON->stage);
#endif
    p9_kick();
    if (s_progress && !netsvc.up) s_progress(netsvc.stage);
}
static void on_log(const char *line) { netlog("wifi: %s", line); }

int pitrex_event(long event, long status, long reason, int flags)
{
    (void)reason;
    if (event >= 0 && event < EV_MAX) { s_ev[event].seen = 1; s_ev[event].status = status; }
    if (netsvc.up && (event == EV_DEAUTH || event == EV_DEAUTH_IND || event == EV_DISASSOC || event == EV_DISASSOC_IND ||
                      (event == EV_LINK && !(flags & LINK_FLAG_UP))))
        s_link_lost = (int)event + 1;
    return event == EV_PSK_SUP;
}

static ulong le32(const uchar *p) { return p[0] | p[1] << 8 | p[2] << 16 | (ulong)p[3] << 24; }
static uint  le16(const uchar *p) { return (uint)(p[0] | p[1] << 8); }
static const uchar *tlv(const uchar *p, const uchar *ep, int tag)
{
    while (p + 1 < ep) {
        const int n = p[1];
        if (p + 2 + n > ep) return 0;
        if (p[0] == tag) return p;
        p += 2 + n;
    }
    return 0;
}
/* one escan record (scan_main.c's on_scan): only the configured network matters here */
static void on_scan(const uchar *p, long len)
{
    enum { BSS_CAP = 16, BSS_SSID_LEN = 18, BSS_SSID = 19, BSS_RSSI = 78, BSS_IE_OFF = 0x74, BSS_IE_LEN = 0x78,
           BSS_MIN = 0x7C, CAP_PRIVACY = 0x10 };
    static const uchar wpa_oui[4] = { 0x00, 0x50, 0xf2, 0x01 };
    if (len < 12 || le32(p) > (ulong)len) return;
    const uint nbss = le16(p + 10);
    p += 12; len -= 12;
    if (nbss == 0) { s_scans++; return; }
    if (len < BSS_MIN || p[BSS_SSID_LEN] != s_ssid_len || memcmp(p + BSS_SSID, s_ssid, (size_t)s_ssid_len)) return;
    const int rssi = (short)le16(p + BSS_RSSI);
    if (s_seen && rssi <= s_rssi) return;
    int sec = (le16(p + BSS_CAP) & CAP_PRIVACY) ? SEC_WEP : SEC_OPEN;
    const ulong ie_off = le32(p + BSS_IE_OFF), ie_len = le32(p + BSS_IE_LEN);
    if (ie_len > 0 && ie_off <= (ulong)len && ie_len <= (ulong)len - ie_off) {
        const uchar *t = p + ie_off, *et = t + ie_len;
        int wpa = 0;
        for (const uchar *v = t; (v = tlv(v, et, 0xdd)) != 0; v += 2 + v[1])
            if (v[1] > 4 && !memcmp(v + 2, wpa_oui, 4)) { wpa = 1; break; }
        if (tlv(t, et, 0x30)) sec = SEC_WPA2;
        else if (wpa) sec = SEC_WPA;
    }
    s_sec = sec; s_rssi = rssi; s_seen = 1;
}
static void on_frame(const uchar *f, long len) { net_rx(f, len); }

static void send_frame(const uint8_t *f, int len)
{
    Block *b = allocb((size_t)len);
    memcpy(b->wp, f, (size_t)len);
    b->wp += len;
    qpass(s_edev->oq, b);
    s_edev->transmit(s_edev);
}

/* ── the card, before the chip has the controller ───────────────────────────────────── */
static int cfg_get(const char *text, const char *key, uchar *out, int max)
{
    const size_t kl = strlen(key);
    for (const char *p = text; *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            int n = 0;
            for (p += kl + 1; *p && *p != '\n' && *p != '\r'; p++, n++)
                if (out && n < max) out[n] = (uchar)*p;
            return n;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return -1;
}
#ifdef NETMON
extern uint8_t netmon_keep_pass[64];         /* (shim.c) */
extern int netmon_keep_pass_len;
static void keep_pass_wipe(void) { memset(netmon_keep_pass, 0, sizeof netmon_keep_pass); netmon_keep_pass_len = -1; }
/* the configuration and the chip's files, as core 0 left them in the table */
static int read_card(void)
{
    struct netmon_table *t = NETMON;
    s_ssid_len = (int)t->ssid_len;
    if (s_ssid_len <= 0 || s_ssid_len > SSID_MAX) return 0;
    memcpy(s_ssid, t->ssid, (size_t)s_ssid_len);
    s_pass_len = (int)t->pass_len;
    if (s_pass_len > PASS_MAX) return 0;
    memcpy(s_pass, t->pass, (size_t)s_pass_len);
    memcpy(netmon_keep_pass, t->pass, (size_t)s_pass_len);     /* (wifi_again's) */
    netmon_keep_pass_len = s_pass_len;
    memset(t->pass, 0, sizeof t->pass);
    t->pass_len = 0;
    if (t->country[0]) { s_cc[0] = t->country[0]; s_cc[1] = t->country[1]; }
    { extern void netmon_publish_ring(void); netmon_publish_ring(); }     /* (radio.log: netmon.h) */
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) {
        const uint8_t *from; uint32_t len;
        if (i < FW_OWN) { from = t->file[i].data; len = t->file[i].len; }
        else if (t->file_alt_magic == NETMON_FILE_ALT_MAGIC) { from = t->file_alt[i - FW_OWN].data; len = t->file_alt[i - FW_OWN].len; }
        else continue;                                  /* (a program from before them: the board's own only) */
        if (!from || !len) { if (i < FW_OWN) return 0; continue; }
        uchar *buf = malloc(len + 4u);                  /* (this image's own heap) */
        if (!buf) { if (i < FW_OWN) return 0; continue; }
        memcpy(buf, from, len);
        s_fw[i].data = buf; s_fw[i].len = len;
    }
    return 1;
}
#else
static int read_card(void)
{
    static char text[CFG_MAX + 1];
    static uvm2_sd_file f;
    uchar cc[2] = { 0, 0 };
    memset(&f, 0, sizeof f);
    if (!uvm2_sd_open("config/wifi.cfg", &f)) return 0;
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
    uvm2_sd_close(&f);
    text[n] = 0;
    s_ssid_len = cfg_get(text, "ssid", s_ssid, SSID_MAX);
    if (s_ssid_len > SSID_MAX) s_ssid_len = SSID_MAX;
    s_pass_len = cfg_get(text, "password", s_pass, PASS_MAX);
    if (cfg_get(text, "country", cc, 2) == 2) { s_cc[0] = (char)cc[0]; s_cc[1] = (char)cc[1]; }
    memset(text, 0, sizeof text);
    if (s_ssid_len <= 0) return 0;
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) {
        char path[64];
        snprintf(path, sizeof path, "wifi/%s", s_fw[i].name);
        memset(&f, 0, sizeof f);
        if (!uvm2_sd_open(path, &f)) { if (i < FW_OWN) return 0; continue; }
        const uint32_t total = f.len;
        uchar *buf = malloc(total + 4u);
        uint32_t got = 0, k;
        while (buf && got < total && (k = uvm2_sd_next(&f, buf + got, total - got)) != 0) got += k;
        uvm2_sd_close(&f);
        if (!buf || got != total) return 0;
        s_fw[i].data = buf; s_fw[i].len = total;
    }
    return 1;
}

/* The file whole, for the two calls below. It holds the password: the caller wipes it. */
static uint32_t cfg_text(char *text)
{
    static uvm2_sd_file f;
    memset(&f, 0, sizeof f);
    if (!uvm2_sd_open("config/wifi.cfg", &f)) { text[0] = 0; return 0; }
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
    uvm2_sd_close(&f);
    text[n] = 0;
    return n;
}

int netsvc_autoconnect(void)
{
    static char text[CFG_MAX + 1];
    uchar v[5] = { 0 };
    cfg_text(text);
    const int n = cfg_get(text, "autoconnect", v, 4);
    memset(text, 0, sizeof text);
    return (n == 4 && !memcmp(v, "true", 4)) || (n == 1 && v[0] == '1');
}

int netsvc_set_autoconnect(int on)
{
    static const char key[] = "autoconnect=";
    static char text[CFG_MAX + 1], out[CFG_MAX + 32];
    const uint32_t n = cfg_text(text);
    uint32_t o = 0;
    if (!n) return 0;                           /* no file: there is no network to join either */
    for (const char *p = text; *p; ) {
        const char *e = strchr(p, '\n');
        const size_t len = e ? (size_t)(e - p + 1) : strlen(p);
        if (strncmp(p, key, sizeof key - 1) != 0) { memcpy(out + o, p, len); o += (uint32_t)len; }
        p += len;
    }
    if (o && out[o - 1] != '\n') out[o++] = '\n';
    o += (uint32_t)snprintf(out + o, 24, "%s%s\n", key, on ? "true" : "false");
    const int w = uvm2_sd_write("config/wifi.cfg", (const unsigned char *)out, o);
    memset(text, 0, sizeof text);
    memset(out, 0, sizeof out);
    return w;
}

#endif

/* ── the driver's process ───────────────────────────────────────────────────────────── */
static int never(void *a) { (void)a; return 0; }

static void worker(void *arg)
{
    enum { WSEC_TKIP_AES = 6, AUTH_WPA_PSK = 0x04, AUTH_WPA2_PSK = 0x80 };
    static Rendez r;
    static char cmd[24];
    (void)arg;
    if (waserror()) {
        memset(s_pass, 0, sizeof s_pass);
        snprintf(netsvc.error, sizeof netsvc.error, "%s", up->errstr ? up->errstr : "?");
        s_failed = 1;
        for (;;) tsleep(&r, never, 0, 1000);
    }
    stage("DRIVER", "PROBE");
    s_edev = p9_ether_probe();
    if (s_edev == 0) error("no driver registered");
    stage("ATTACH", "");
    s_edev->attach(s_edev);
    if (s_cc[0]) {
        if (!waserror()) {
            snprintf(cmd, sizeof cmd, "country %s", s_cc);
            s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
            poperror();
        }
    }
    stage("SCAN", "");
    snprintf(cmd, sizeof cmd, "escan 2");
    s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
    for (const uint32_t t0 = p9_ms(); !(s_seen && s_scans > 0); tsleep(&r, never, 0, 100))
        if ((uint32_t)(p9_ms() - t0) > 30000u) error("configured network not seen in 30 s");
    snprintf(cmd, sizeof cmd, "escan 0");
    s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
    tsleep(&r, never, 0, 500);
    if (s_sec == SEC_WEP) error("WEP networks are not joined");
    if (s_sec != SEC_OPEN && (s_pass_len < 8 || s_pass_len > 63)) error("password must be 8 to 63 characters");
    net_init(s_edev->ea, send_frame);
    p9_hooks.frame = on_frame;
    p9_wifi_join(s_edev, (char *)s_ssid, s_pass, s_sec == SEC_OPEN ? 0 : s_pass_len, s_sec == SEC_OPEN ? 0 : WSEC_TKIP_AES,
                 s_sec == SEC_OPEN ? 0 : s_sec == SEC_WPA2 ? AUTH_WPA2_PSK : AUTH_WPA_PSK);
    memset(s_pass, 0, sizeof s_pass);
    stage("HANDSHAKE", "");
    for (const uint32_t t0 = p9_ms(); s_sec != SEC_OPEN && !(s_ev[EV_PSK_SUP].seen && s_ev[EV_PSK_SUP].status == PSK_SUP_KEYED); tsleep(&r, never, 0, 50)) {
        if (s_ev[EV_DEAUTH_IND].seen || s_ev[EV_DISASSOC_IND].seen) error("thrown out: wrong password?");
        if ((uint32_t)(p9_ms() - t0) > 8000u) break;
    }
    stage("DHCP", "");
    net_start(p9_ms());
#ifdef NETMON
    recv_init();
    sock_init();
#else
    load_init();
#endif
    poperror();
    for (;;) {
        net_poll(p9_ms());
#ifdef NETMON
        sock_poll(p9_ms());
        recv_tick(p9_ms());
#endif
        if (net.state == NET_BOUND) {
            if (!netsvc.up) {
                netsvc.up = 1;
                snprintf(netsvc.stage, sizeof netsvc.stage, "IP %d.%d.%d.%d", net.ip[0], net.ip[1], net.ip[2], net.ip[3]);
                netlog("wifi: up, %s", netsvc.stage);
#ifdef NETMON
                memcpy(NETMON->stage, netsvc.stage, sizeof NETMON->stage);
                for (int k = 0; k < 4; k++) NETMON->ip[k] = net.ip[k];
                NETMON->state = NETMON_UP;
#endif
            }
            log_flush();
        }
#ifdef NETMON
        /* A NETWORK THAT WAS UP AND IS LOST IS JOINED AGAIN HERE, IN PLACE. The password was
         * wiped from this side when the join was asked for, but the chip still holds it, so
         * the association alone is asked for again (p9_wifi_rejoin) and then an address.
         * Nothing else is touched: Bluetooth, on the same chip, keeps its devices (the
         * first way — the whole radio down and up from core 0 — dropped a speaker and a
         * controller each time, 2026-12-07). Only when REJOIN_TRIES of these have failed is
         * the loss said to core 0 (`wifi_lost`), which then does it that whole way. */
        {
            enum { REJOIN_FIRST_MS = 2000, REJOIN_EVERY_MS = 15000, REJOIN_TRIES = 4 };
            static int rejoining, tries;
            static uint32_t rejoin_at;
            if (s_link_lost && netsvc.up) {
                netlog("wifi: the network is lost (event %d): joining it again in place", s_link_lost - 1);
                netsvc.up = 0;
                s_link_lost = 0;
                snprintf(netsvc.stage, sizeof netsvc.stage, "JOINING AGAIN");
                memcpy(NETMON->stage, netsvc.stage, sizeof NETMON->stage);
                memset((void *)NETMON->ip, 0, sizeof NETMON->ip);
                NETMON->state = NETMON_STARTING;
                net_start(p9_ms());                     /* (no address until it is asked for again) */
                rejoining = 1; tries = 0;
                rejoin_at = p9_ms() + REJOIN_FIRST_MS;
            } else if (rejoining && netsvc.up) {
                netlog("wifi: joined again in place (try %d)", tries);
                rejoining = 0;
            } else if (rejoining && (int32_t)(p9_ms() - rejoin_at) >= 0) {
                if (tries++ >= REJOIN_TRIES) {
                    netlog("wifi: not joined again in place: core 0 is told");
                    rejoining = 0;
                    snprintf(netsvc.stage, sizeof netsvc.stage, "LINK LOST");
                    memcpy(NETMON->stage, netsvc.stage, sizeof NETMON->stage);
                    NETMON->state = NETMON_FAILED;
                    NETMON->wifi_lost++;
                } else {
                    memset(s_ev, 0, sizeof s_ev);
                    if (!waserror()) { p9_wifi_rejoin(s_edev); poperror(); }
                    else netlog("wifi: joining again: %s", up->errstr ? up->errstr : "?");
                    net_start(p9_ms());
                    rejoin_at = p9_ms() + REJOIN_EVERY_MS;
                }
            }
        }
#endif
        tsleep(&r, never, 0, 2);
    }
}

#ifdef NETMON
#ifndef NETMON_LOCAL
/* ── THE MONITOR'S TWO ENTRIES (start.S). ── */
/* Core 2 has its stack and its memory map: say so, and wait for core 0 to want something. */
void netmon_wait_go(void)
{
    struct netmon_table *t = NETMON;
    t->state = NETMON_IDLE;
    t->bt_state = NETMON_BT_OFF;
    UVM2_PITREX_SOUND->on = 0;                          /* (no radio is running: nobody takes a game's sound) */
    t->magic = NETMON_MAGIC;
    for (;;) {
        t->beat++;
        const uint32_t n = t->order_n;
        if (n != t->done) {
            const uint32_t order = t->order;
            if (order == NETMON_ORDER_PARK) {           /* this image is about to be replaced */
                t->magic = 0;
                t->done = n;
                ((void (*)(void))NETMON_PARK)();
            }
            if (order & (NETMON_ORDER_WIFI | NETMON_ORDER_BT)) return;      /* (netmon_main takes it) */
            t->done = n;
        }
        p9_microdelay(200);
    }
}

#endif

/* The WiFi side started: what core 0 left in the table read, the chip's files given to the
 * driver, its half of the chip powered from nothing, and its process begun */
static void wifi_power_up(void);
static void wifi_start(void)
{
    struct netmon_table *t = NETMON;
    t->state = NETMON_STARTING;
    stage("READ", "TABLE");
    if (!read_card()) { snprintf(netsvc.error, sizeof netsvc.error, "no network name, or the chip's files are missing"); return; }
    wifi_power_up();
}
/* the chip's files handed to the driver, its WiFi half powered from nothing, its process begun */
static void wifi_power_up(void)
{
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) if (s_fw[i].data) p9_file_add(s_fw[i].name, s_fw[i].data, s_fw[i].len);
    sdio_gpio_out(WL_ON_PIN, 0); p9_delay(50);
    sdio_gpio_out(WL_ON_PIN, 1); p9_delay(250);
    p9_spawn("wifi", worker, 0);
}

/* THE WIFI SIDE AS IF FOR THE FIRST TIME, in a life that goes on (Bluetooth's): its processes
 * stopped, and every variable of its files as built — the driver's, the IP stack's, this
 * file's. The linker puts them first in .data and .bss (netmon.ld), and start.S kept the
 * image's .data as built at __data_keep. What it took from the heap and still holds is
 * left there, but for the chip's files, the bulk of it. Only the first process may call it. */
extern char __data_start[], __data_keep[], __wifi_data_start[], __wifi_data_end[], __wifi_bss_start[], __wifi_bss_end[];
extern char *netmon_heap_end(void);
static void wifi_fresh(void)
{
    p9_stop_all_but("bt");
    p9_fatal = nil;                                     /* (a WiFi process that died said so here: it is gone) */
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) if (s_fw[i].data) free((void *)s_fw[i].data);
    memcpy(__wifi_data_start, __data_keep + (__wifi_data_start - __data_start), (size_t)(__wifi_data_end - __wifi_data_start));
    memset(__wifi_bss_start, 0, (size_t)(__wifi_bss_end - __wifi_bss_start));
}

/* THE WIFI SIDE'S PULSE in the table's spare words, for the menu's WiFi screen: the
 * state can say "up" with nothing moving (a big transfer stopped the network for good,
 * 2026-12-09), and with the network gone the screen is the only way to see it. */
/* a program's PC samples to the log (netmon.h, watch_magic): every WATCH_MS while they move,
 * the last PC, the two LRs, the mode, and the four PCs before */
static void watch(struct netmon_table *t)
{
    enum { WATCH_MS = 2000 };
    static uint32_t next, said;
    const uint32_t now = p9_ms();
    if (t->watch_magic != NETMON_WATCH_MAGIC || (int32_t)(now - next) < 0) return;
    next = now + WATCH_MS;
    const uint32_t a = t->watch_addr;
    if (a < 0x8000u || a >= 0x06000000u || (a & 3u)) return;
    const volatile uint32_t *w = (const volatile uint32_t *)a;
    const uint32_t n = w[0];
    if (n == said) return;
    said = n;
    netlog("pc: %lu samples, pc %08lx lr_svc %08lx lr_usr %08lx mode %02lx; before %08lx %08lx %08lx %08lx",
           (unsigned long)n, (unsigned long)w[1], (unsigned long)w[3], (unsigned long)w[5], (unsigned long)(w[2] & 0x1Fu),
           (unsigned long)w[8 + ((n - 1) & 63u)], (unsigned long)w[8 + ((n - 2) & 63u)],
           (unsigned long)w[8 + ((n - 3) & 63u)], (unsigned long)w[8 + ((n - 4) & 63u)]);
}

extern uint32_t netmon_stall_restarts;      /* (shim.c: not the WiFi side's, so a restart keeps it) */
static void pulse(struct netmon_table *t)
{
    const struct p9_wl_stats *w = &p9_wl_stats;
    const struct p9_sdio_stats *d = &p9_sdio_stats;
    const uint32_t now = p9_ms();
    t->spare[0] = NETMON_PULSE_MAGIC;
    t->spare[1] = w->tx;
    t->spare[2] = w->rx;
    t->spare[3] = (w->tx ? (now - w->tx_ms) / 1000u : 0) | (w->rx ? (now - w->rx_ms) / 1000u : 0) << 16;  /* seconds since each */
    t->spare[4] = w->ints_or;
    t->spare[5] = (uint32_t)w->txseq | (uint32_t)w->txwindow << 8 | (uint32_t)w->fcmask << 16 | (uint32_t)w->where << 24;
    t->spare[6] = w->mbox_or;
    t->spare[7] = s_edev ? qlen(s_edev->oq) : 0;
    t->spare[8] = (d->errors & 0xFFFFu) | netmon_stall_restarts << 16;
    t->spare[9] = (w->ch[0] & 0xFFFFu) | w->ch[1] << 16;                 /* control and event frames */
    t->spare[10] = w->ev[(w->evn - 1) & 3] | w->ev[(w->evn - 2) & 3] << 8 | (w->glomsuper & 0xFFu) << 16 | (w->ch[3] & 0xFFu) << 24;
}

/* THE CHIP STOPS SENDING: its send window closes and never opens again while frames still
 * come in (2026-12-09: from 16 KB to 9 MB into a big transfer, five times in a morning and
 * then not once in four; no SDIO error, Bluetooth off or on). Only a restart of the WiFi
 * side brings it back, so after STALL_MS of a closed window with frames waiting the side is
 * restarted here, as the menu's off and on would: the transfer in progress survives it
 * (recv.c's state is not the side's) and its sender waits. */
enum { STALL_MS = 3000 };
static uint32_t s_stall_since;
#define s_stall_restarts netmon_stall_restarts
static int stalled(uint32_t now)
{
    const struct p9_wl_stats *w = &p9_wl_stats;
    const int closed = w->txseq == w->txwindow || (w->fcmask & 4u) || w->hold;
    /* (only once frames have gone each way since the side came up: before the chip's first
     * frame its window reads 0/0, closed, and the last send is at time 0) */
    if (!netsvc.up || !s_edev || !w->tx || !w->rx || !closed || !qlen(s_edev->oq) || (uint32_t)(now - w->tx_ms) < STALL_MS) {
        s_stall_since = 0;
        return 0;
    }
    if (!s_stall_since) s_stall_since = now;
    return (uint32_t)(now - s_stall_since) >= STALL_MS;
}

/* THE WIFI SIDE AGAIN, by itself: as wifi_fresh and wifi_start, but with what read_card took
 * kept: the table no longer has the password (read_card wipes it there), and core 0, which
 * would write it again, may be a game. The network's name and password, the country and
 * the chip's files are held across the reset of the side's variables. */
static void wifi_again(void)
{
    struct netmon_table *t = NETMON;
    /* (on this process's stack: a static here would be one of the side's own, wiped below) */
    uchar ssid[sizeof s_ssid], pass[sizeof s_pass];
    char cc[sizeof s_cc];
    struct { uchar *data; ulong len; } fw[sizeof s_fw / sizeof s_fw[0]];
    const int ssid_len = s_ssid_len, pass_len = s_pass_len;
    memcpy(ssid, s_ssid, sizeof ssid); memcpy(pass, s_pass, sizeof pass); memcpy(cc, s_cc, sizeof cc);
    for (unsigned i = 0; i < sizeof fw / sizeof fw[0]; i++) { fw[i].data = s_fw[i].data; fw[i].len = s_fw[i].len; }
    p9_stop_all_but("bt");
    sdio_gpio_out(WL_ON_PIN, 0);
    p9_fatal = nil;
    memcpy(__wifi_data_start, __data_keep + (__wifi_data_start - __data_start), (size_t)(__wifi_data_end - __wifi_data_start));
    memset(__wifi_bss_start, 0, (size_t)(__wifi_bss_end - __wifi_bss_start));
    memcpy(s_ssid, ssid, sizeof ssid); memcpy(s_pass, pass, sizeof pass); memcpy(s_cc, cc, sizeof cc);
    s_ssid_len = ssid_len; s_pass_len = pass_len;
    if (netmon_keep_pass_len >= 0) {         /* (s_pass itself was wiped at the first join) */
        memcpy(s_pass, netmon_keep_pass, sizeof s_pass < sizeof netmon_keep_pass ? sizeof s_pass : sizeof netmon_keep_pass);
        s_pass_len = netmon_keep_pass_len;
    }
    for (unsigned i = 0; i < sizeof fw / sizeof fw[0]; i++) { s_fw[i].data = fw[i].data; s_fw[i].len = fw[i].len; }
    memset(pass, 0, sizeof pass);
    memset((void *)t->ip, 0, sizeof t->ip);
    t->error[0] = 0;
    t->state = NETMON_STARTING;
    stage("WIFI", "AGAIN");
    wifi_power_up();
}

#ifndef NETMON_LOCAL
/* One life of the monitor: what core 0 wants is brought up and served until it wants
 * something else; then both radios go off and this returns. .data and .bss are as built
 * each time (start.S), so the drivers always come up for the first time. */
void netmon_main(void)
{
    struct netmon_table *t = NETMON;
    uint32_t life = t->order_n, want = t->order;
    t->error[0] = 0;
    t->bt_status[0] = 0;
    t->bt_devices = 0;
    p9_proc_init();
    p9_hooks.log = on_log;
    p9_hooks.stage = stage;
    p9_hooks.scan = on_scan;
    if (want & NETMON_ORDER_BT) {
        t->bt_state = NETMON_BT_STARTING;
        p9_spawn("bt", bt_worker, 0);
    }
    if (want & NETMON_ORDER_WIFI) wifi_start();
    t->done = life;                                     /* taken */
    for (;;) {
        t->beat++;
        pulse(t);
        watch(t);
        if ((want & NETMON_ORDER_WIFI) && stalled(p9_ms())) {
            const struct p9_wl_stats *w = &p9_wl_stats;
            s_stall_restarts++;
            netlog("wifi: sending stopped (window %02x/%02x, fc %02x, hold %lu, %u queued, %lu ms since the last frame out, %lu since the last in; %lu out, %lu in, full %lu fc %lu): the WiFi side starts again (%lu)",
                   w->txseq, w->txwindow, w->fcmask, (unsigned long)w->hold, qlen(s_edev->oq), (unsigned long)(p9_ms() - w->tx_ms),
                   (unsigned long)(p9_ms() - w->rx_ms), (unsigned long)w->tx, (unsigned long)w->rx, (unsigned long)w->txfull,
                   (unsigned long)w->txfc, (unsigned long)s_stall_restarts);
            wifi_again();
            continue;
        }
        if (want & NETMON_ORDER_WIFI) {
            if (!netsvc.error[0] && p9_fatal) snprintf(netsvc.error, sizeof netsvc.error, "%s", p9_fatal);
            if (netsvc.error[0] && t->state != NETMON_FAILED) {
                memcpy(t->error, netsvc.error, sizeof t->error);
                t->state = NETMON_FAILED;
            }
        }
        p9_yield();
        if (t->order_n != life) {
            memset(s_pass, 0, sizeof s_pass);
            keep_pass_wipe();                           /* (core 0 gives it again if the side comes on) */
            /* ONLY THE WIFI SIDE OFF: Bluetooth goes on in this life, its devices connected.
             * The WiFi side's processes (the driver's own among them) are stopped where they
             * stand, and its half of the chip loses its power; its pins are core 0's again
             * once this says it is done (netmon_stop). Before, 2026-12-08: the whole life
             * ended and began again, and the speaker went with it. Turning the WiFi side on
             * again still begins a new life: its driver comes up only once in each. */
            const uint32_t now_want = t->order;
            /* ...AND ONLY THE WIFI SIDE ON: the same, the other way. Its driver comes up once in
             * a life, so its variables are put back as built first (wifi_fresh). */
            if (!(want & NETMON_ORDER_WIFI) && (want & NETMON_ORDER_BT) && now_want == (want | NETMON_ORDER_WIFI)) {
                wifi_fresh();
                t->error[0] = 0;
                netlog("wifi: on again in this life; Bluetooth goes on (heap at %lu KB)", (unsigned long)((uintptr_t)netmon_heap_end() - (uintptr_t)__data_start) / 1024u);
                wifi_start();
                want = now_want;
                life = t->order_n;
                t->done = life;
                continue;
            }
            if ((want & NETMON_ORDER_WIFI) && (want & NETMON_ORDER_BT) && now_want == (want & ~(uint32_t)NETMON_ORDER_WIFI)) {
                p9_stop_all_but("bt");
                sdio_gpio_out(WL_ON_PIN, 0);
                memset((void *)t->ip, 0, sizeof t->ip);
                t->error[0] = 0;
                t->state = NETMON_IDLE;
                netlog("wifi: off; Bluetooth goes on in this life");
                want = now_want;
                life = t->order_n;
                t->done = life;
                continue;
            }
            if (want & NETMON_ORDER_BT) {               /* a connected device is told first (bt.c) */
                extern volatile int bt_leaving, bt_left;
                bt_leaving = 1;
                for (const uint32_t t0 = p9_ms(); !bt_left && (uint32_t)(p9_ms() - t0) < 600u; ) p9_yield();
            }
            sdio_gpio_out(WL_ON_PIN, 0);                /* the radio off; its pins are core 0's to move */
            sdio_gpio_out(BT_ON_PIN, 0);
            return;                                     /* (netmon_wait_go says it is done, or starts the next life) */
        }
    }
}
#else
/* ── THE FIRST ZERO: THE MONITOR CALLED BY THE PROGRAM (../../netmon/local.h). ──
 * One core, so no core 2 to run netmon_main's loop. An order is taken the moment it is
 * given (netmon_local_take), with netmon_main's same three ways of taking it, and a turn of
 * its loop is taken each time the program polls (netmon_local_turn): there the driver's
 * processes run until each of them waits again. A life begins with every variable of the
 * image as built (local.c), as start.S gives core 2 each time. */
#include "uvm2_pitrex_pad.h"
#include "local.h"
#define LOCAL NETMON_LOCAL_STATE
void netmon_local_fresh(void);                          /* local.c */
void bt_port_park(void);                                /* bt.c: the serial port, between programs */
void bt_port_resume(void);

static void local_begin(uint32_t want)
{
    struct netmon_table *t = NETMON;
    netmon_local_fresh();
    t->error[0] = 0;
    t->bt_status[0] = 0;
    t->bt_devices = 0;
    p9_proc_init();
    p9_hooks.log = on_log;
    p9_hooks.stage = stage;
    p9_hooks.scan = on_scan;
    if (want & NETMON_ORDER_BT) {
        t->bt_state = NETMON_BT_STARTING;
        sdio_gpio_out(BT_ON_PIN, 0);        /* an output from now, not from the worker's first turn: it is what says the radio is on (netmon_alive) */
        p9_spawn("bt", bt_worker, 0);
    }
    if (want & NETMON_ORDER_WIFI) wifi_start();
    LOCAL->alive = NETMON_LOCAL_ALIVE;
    LOCAL->want = want;
    LOCAL->seen_us = uvm2_now_us();
}

/* the life's end, as netmon_main's: a connected device told first, both radios off, every
 * process stopped */
static void local_end(void)
{
    struct netmon_table *t = NETMON;
    memset(s_pass, 0, sizeof s_pass);
    keep_pass_wipe();
    if (LOCAL->want & NETMON_ORDER_BT) {
        extern volatile int bt_leaving, bt_left;
        bt_leaving = 1;
        for (const uint32_t t0 = p9_ms(); !bt_left && (uint32_t)(p9_ms() - t0) < 600u; ) p9_yield();
    }
    sdio_gpio_out(WL_ON_PIN, 0);
    sdio_gpio_out(BT_ON_PIN, 0);
    p9_stop_all_but("-");                               /* (no process is called that) */
    LOCAL->alive = 0;
    LOCAL->want = 0;
    memset((void *)t->ip, 0, sizeof t->ip);
    t->state = NETMON_IDLE;
    t->bt_state = NETMON_BT_OFF;
    UVM2_PITREX_SOUND->on = 0;
    UVM2_PITREX_PAD->on = 0;
}

void netmon_local_take(void)
{
    struct netmon_table *t = NETMON;
    const uint32_t n = t->order_n;
    if (n == t->done) return;
    if (LOCAL->alive == NETMON_LOCAL_ALIVE) bt_port_resume();
    const uint32_t now_want = t->order & (NETMON_ORDER_WIFI | NETMON_ORDER_BT), want = LOCAL->want;
    if (LOCAL->alive != NETMON_LOCAL_ALIVE) {
        if (now_want) local_begin(now_want);
    } else if (now_want == want) {
    } else if (!(want & NETMON_ORDER_WIFI) && (want & NETMON_ORDER_BT) && now_want == (want | NETMON_ORDER_WIFI)) {
        wifi_fresh();                                   /* only the WiFi side on (netmon_main's second way) */
        t->error[0] = 0;
        wifi_start();
        LOCAL->want = now_want;
    } else if ((want & NETMON_ORDER_WIFI) && (want & NETMON_ORDER_BT) && now_want == (want & ~(uint32_t)NETMON_ORDER_WIFI)) {
        memset(s_pass, 0, sizeof s_pass);               /* only the WiFi side off (its third) */
        keep_pass_wipe();
        p9_stop_all_but("bt");
        sdio_gpio_out(WL_ON_PIN, 0);
        memset((void *)t->ip, 0, sizeof t->ip);
        t->error[0] = 0;
        t->state = NETMON_IDLE;
        LOCAL->want = now_want;
    } else {
        local_end();
        if (now_want) local_begin(now_want);
    }
    t->done = n;
}

/* WHAT IT COSTS THE PROGRAM, SAID every few seconds: a turn is time taken from the frame */
static void cost(uint32_t t0)
{
    enum { SAY_US = 5000000 };
    const uint32_t now = uvm2_now_us(), us = now - t0;
    LOCAL->seen_us = now;
    LOCAL->turns++;
    LOCAL->turns_us += us;
    if (us > LOCAL->turn_max_us) LOCAL->turn_max_us = us;
    if ((uint32_t)(now - LOCAL->said_us) < SAY_US) return;
    netlog("monitor: %lu turns, %lu us each, the longest %lu us; %lu us of each second", (unsigned long)LOCAL->turns,
           (unsigned long)(LOCAL->turns_us / LOCAL->turns), (unsigned long)LOCAL->turn_max_us,
           (unsigned long)((uint64_t)LOCAL->turns_us * 1000000u / (uint32_t)(now - LOCAL->said_us)));
    LOCAL->turns = LOCAL->turns_us = LOCAL->turn_max_us = 0;
    LOCAL->said_us = now;
}

void netmon_local_turn(void)
{
    struct netmon_table *t = NETMON;
    const uint32_t t0 = uvm2_now_us();
    t->beat++;
    if (LOCAL->alive != NETMON_LOCAL_ALIVE) return;
    const uint32_t want = LOCAL->want;
    bt_port_resume();
    pulse(t);
    if ((want & NETMON_ORDER_WIFI) && stalled(p9_ms())) {
        s_stall_restarts++;
        netlog("wifi: sending stopped: the WiFi side starts again (%lu)", (unsigned long)s_stall_restarts);
        wifi_again();
        return;
    }
    if (want & NETMON_ORDER_WIFI) {
        if (!netsvc.error[0] && p9_fatal) snprintf(netsvc.error, sizeof netsvc.error, "%s", p9_fatal);
        if (netsvc.error[0] && t->state != NETMON_FAILED) {
            memcpy(t->error, netsvc.error, sizeof t->error);
            t->state = NETMON_FAILED;
        }
    }
    p9_yield();
    cost(t0);
}
void netmon_local_park(void) { if (LOCAL->alive == NETMON_LOCAL_ALIVE) bt_port_park(); }
#endif
#else
unsigned char disk_initialize(unsigned char drv);       /* the board library's card driver (sd.c: DSTATUS, BYTE) */

/* everything up to the driver's process being there; own_controller: the card goes to
 * SDHOST first, so that the program may read it while the radio comes up */
static int bring_up(int own_controller)
{
    stage("READ", "CARD");
    if (!read_card()) {
        snprintf(netsvc.error, sizeof netsvc.error, "config/wifi.cfg or wifi/ firmware not read");
        return 0;
    }
    sd_mux_capture_sd();
    if (own_controller && !sd_mux_card_to_sdhost()) {
        memset(s_pass, 0, sizeof s_pass);
        snprintf(netsvc.error, sizeof netsvc.error, "the card did not start on SDHOST");
        return 0;
    }
    p9_proc_init();
    p9_hooks.log = on_log;
    p9_hooks.stage = stage;
    p9_hooks.scan = on_scan;
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) if (s_fw[i].data) p9_file_add(s_fw[i].name, s_fw[i].data, s_fw[i].len);
    /* the first Zero: always off and on, a program before may have left it half set up
     * (scan_main.c says when that was seen) */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
    if (sdio_gpio_fsel(WL_ON_PIN) != FSEL_OUTPUT || !sdio_gpio_level(WL_ON_PIN))
#endif
    {
        sdio_gpio_out(WL_ON_PIN, 0); delay(50);
        sdio_gpio_out(WL_ON_PIN, 1); delay(250);
    }
    sd_mux_wifi_up();               /* (netsvc_start: no disk access happens before the driver has set the
                                     *  controller up, it does not return until then. netsvc_begin: the card
                                     *  is on the other controller) */
    p9_spawn("wifi", worker, 0);
    netsvc.started = 1;
    return 1;
}

int netsvc_start(void (*progress)(const char *))
{
    s_progress = progress;
    if (!bring_up(0)) return 0;
    for (const uint32_t t0 = p9_ms(); !netsvc.up && !s_failed && !p9_fatal; ) {
        p9_yield();
        if ((uint32_t)(p9_ms() - t0) > 60000u) { snprintf(netsvc.error, sizeof netsvc.error, "no address in 60 s"); break; }
    }
    if (p9_fatal && !netsvc.error[0]) snprintf(netsvc.error, sizeof netsvc.error, "%s", p9_fatal);
    if (netsvc.error[0]) netlog("netsvc: %s", netsvc.error);
    return netsvc.up;
}

int netsvc_begin(void)
{
    s_progress = 0;
    return bring_up(1);
}

void netsvc_stop(void)
{
    if (!netsvc.started) return;
    netsvc.started = 0;
    netsvc.up = 0;
    s_edev = 0;
    memset(s_pass, 0, sizeof s_pass);
    sdio_gpio_out(WL_ON_PIN, 0);                /* the WiFi chip off */
    sdio_pins_to_card();
    sd_mux_release();
    disk_initialize(0);                         /* (the other controller left the card in a state this one never set) */
    snprintf(netsvc.stage, sizeof netsvc.stage, "OFF");
}

void netsvc_poll(void)
{
    if (!netsvc.started) return;
    if (p9_fatal && !netsvc.error[0]) snprintf(netsvc.error, sizeof netsvc.error, "%s", p9_fatal);
    const uint32_t t0 = uvm2_now_us();
    p9_yield();
    netsvc.poll_us_last = uvm2_now_us() - t0;
    if (netsvc.poll_us_last > netsvc.poll_us_max) netsvc.poll_us_max = netsvc.poll_us_last;
    load_poll();
    if (load.ready && (uint32_t)(uvm2_now_us() / 1000u - load.ready_ms) > 300u) load_run_received();
}
#endif
