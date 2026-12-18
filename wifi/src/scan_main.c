/* wifiscan — step 2 of WiFi on the PiTrex: load the chip's firmware and list the networks.
 *
 * The driver is Plan 9's ether4330.c (plan9/), on the compatibility layer next to it. This
 * file reads what is needed from the card FIRST (the chip takes the card's controller away),
 * starts the driver in a process of its own and draws.
 *
 * THE SCREEN WHILE THE CHIP COMES UP (a line each; a photo of it is the only debug channel):
 *   0  WIFISCAN 2 T<s>            seconds since start when this frame was built
 *   1  C S<n> P<n> <cc> <bin> <nv> <clm>
 *                                 wifi.cfg: LENGTH of the ssid and of the password (-1 = key
 *                                 absent), the country code; then the bytes read of the
 *                                 firmware, its nvram and its clm blob (0 = not read)
 *   2  P41 F<f> L<l> B<MHz>M <kHz>K W<1|4>
 *                                 GPIO 41 (the chip's power) function and level as found;
 *                                 the controller's base clock; the bus clock; data lines
 *   3  ST <what> <detail>         the step in progress (the last one begun)
 *   4  SD N<cmds> E<errors> C<cmd> A<arg>
 *                                 SDIO commands sent, failed, and the last one's index and
 *                                 argument (hex)
 *   5  ER C<cmd> A<arg> I<intr>   the last FAILED command and the controller's INTERRUPT
 *                                 register then (FFFFFFFF = cut by the watchdog); D<n> data
 *                                 phases failed
 *   6  the driver's last informative line (CHIP ..., ADDR ...)
 *   7-8 the FIRST other line the driver printed since the step began (the root cause)
 *   9  the LAST line printed; FAIL <error text> when it stopped
 *
 * THE SCREEN ONCE SCANNING:
 *   0  CFG NET SEEN <0|1> N<nets> R<records> S<scans> T<s>
 *                                 whether wifi.cfg's ssid was among the names seen; names
 *                                 in the table; scan records received; scans completed
 *   1  SD N<cmds> E<errors> I<card interrupts> P<polls instead>
 *   2  MAC <address> CC<1|0|-> A<n>   the chip's address; country set / refused / none in
 *                                 the file; times the scan was armed again
 *   3-9 <name> <channel> <dBm> <OPN|WEP|WPA|WP2>, strongest first
 *       (line 9 is the driver's last line instead, if it printed one after scanning began)
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "sdio.h"
#include "p9compat.h"
#ifdef WIFI_JOIN
#include "net.h"
#endif
#ifdef WIFI_LOAD
#include "load.h"
#endif

uint32_t uvm2_now_us(void);

#define LINES    10
#define LINE_LEN 31                 /* 30 characters and the NUL */
#define LEFT     (-115)
#define TOP_Y    100
#define STEP     20
#define SCALE    3
#define BRIGHT   0x70

#define WL_ON_PIN    41
#if defined(WIFI_LOAD)
#ifdef LOAD_PAD_BYTES
#define TITLE "WIFILOAD 4E PAD"
#else
#define TITLE "WIFILOAD 4F"
#endif
#elif defined(WIFI_JOIN)
#define TITLE "WIFIJOIN 3"
#else
#define TITLE "WIFISCAN 2"
#endif
#define FSEL_OUTPUT  1u
#define CFG_PATH     "config/wifi.cfg"
#define CFG_MAX      512
#define FW_DIR       "wifi/"
#define SSID_MAX     32
#define NETS_MAX     48
#define SCAN_SECS    5              /* the driver's timer starts a scan this often */
#define REARM_MS     20000u         /* no scan completed for this long: ask again */
#define IDLE_DRAW_MS 100u           /* a frame this often while the chip comes up */
#define PROGRESS_STEP 65536u        /* a frame each this many bytes of a file uploaded */

enum { SEC_OPEN, SEC_WEP, SEC_WPA, SEC_WPA2 };
static const char *const s_sec_name[] = { "OPN", "WEP", "WPA", "WP2" };

/* the firmware files the driver's table names for this chip, read whole into memory */
/* Read before the chip is asked, so chosen by the board: the Zero 2 W has a 43436 (43430 rev 2
 * in the driver's table), the Zero W a 43430 rev 1 (wifiprobe, 2026-12-18). */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define FW_CHIP "brcmfmac43436-sdio"
#else
#define FW_CHIP "brcmfmac43430-sdio"
#endif
static struct fw_file { const char *name; uchar *data; ulong len; } s_fw[] = {
    { FW_CHIP ".bin", 0, 0 },
    { FW_CHIP ".txt", 0, 0 },
    { FW_CHIP ".clm_blob", 0, 0 },
};

/* wifi.cfg. The ssid's TEXT is only ever compared, never shown. */
static uchar s_cfg_ssid[SSID_MAX + 1];
static int   s_cfg_ssid_len = -1, s_cfg_pass_len = -1;
static char  s_cfg_cc[3] = "--";
#ifdef WIFI_JOIN
/* The password: kept only until the chip has it, never shown, never logged. */
#define PASS_MAX 64
static uchar s_cfg_pass[PASS_MAX];
#endif

static struct net {
    uchar ssid[SSID_MAX];
    uchar ssid_len;
    uchar bssid[6];
    uchar chan;
    uchar sec;
    short rssi;
} s_net[NETS_MAX];
static int      s_nets, s_cfg_seen;
static struct net s_cfg_net;        /* the configured network's strongest access point */
static uint32_t s_records, s_scans, s_rearms, s_last_scan_ms;

enum { MODE_BRINGUP, MODE_SCAN, MODE_FAILED, MODE_NET };
static int      s_mode = MODE_BRINGUP;
static int      s_dirty = 1;
static uint32_t s_pin_fsel;
static int      s_pin_level;
static int      s_cc_state = -1;        /* -1 none, 0 refused, 1 set */
static Ether   *s_edev;
static uint32_t s_t0_us, s_progress_at;

static char s_stage[LINE_LEN * 2];
static char s_info[LINE_LEN];
static char s_first[LINE_LEN * 2];      /* two screen lines */
static char s_last[LINE_LEN];
static int  s_scan_msg;                 /* the driver printed something since scanning began */

/* ── the screen ─────────────────────────────────────────────────────────────────────── */

/* the font has ASCII 32..90: lower case folds, anything else shows as '?' */
static void put(char *dst, size_t max, const char *src)
{
    size_t i = 0;
    for (; src[i] && i + 1 < max; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c < 32 || c > 90) c = '?';
        dst[i] = (char)c;
    }
    dst[i] = 0;
}
static void fmt(char *dst, size_t max, const char *f, ...) __attribute__((format(printf, 3, 4)));
static void fmt(char *dst, size_t max, const char *f, ...)
{
    char tmp[96];
    va_list ap;
    va_start(ap, f);
    vsnprintf(tmp, sizeof tmp, f, ap);
    va_end(ap);
    put(dst, max, tmp);
}

static uint32_t secs(void) { return (uint32_t)(uvm2_now_us() - s_t0_us) / 1000000u; }

static void build_bringup(char l[LINES][LINE_LEN])
{
    const struct p9_sdio_stats *s = &p9_sdio_stats;
    fmt(l[0], LINE_LEN, TITLE " T%lu", (unsigned long)secs());
    fmt(l[1], LINE_LEN, "C S%d P%d %s %lu %lu %lu", s_cfg_ssid_len, s_cfg_pass_len, s_cfg_cc,
        s_fw[0].len, s_fw[1].len, s_fw[2].len);
    fmt(l[2], LINE_LEN, "P41 F%lu L%d B%luM %luK W%d", (unsigned long)s_pin_fsel, s_pin_level,
        (unsigned long)(s->base_hz / 1000000u), (unsigned long)(s->hz / 1000u), s->width4 ? 4 : 1);
    fmt(l[3], LINE_LEN, "ST %s", s_stage);
    fmt(l[4], LINE_LEN, "SD N%lu E%lu C%lu A%08lX", (unsigned long)s->cmds, (unsigned long)s->errors,
        (unsigned long)s->last_cmd, (unsigned long)s->last_arg);
    if (s->errors || s->data_errors)
        fmt(l[5], LINE_LEN, "ER C%lu A%08lX I%08lX D%lu", (unsigned long)s->err_cmd,
            (unsigned long)s->err_arg, (unsigned long)s->err_intr, (unsigned long)s->data_errors);
    put(l[6], LINE_LEN, s_info);
    put(l[7], LINE_LEN, s_first);
    if (strlen(s_first) > LINE_LEN - 1) put(l[8], LINE_LEN, s_first + LINE_LEN - 1);
    put(l[9], LINE_LEN, s_last);
}

static void build_scan(char l[LINES][LINE_LEN])
{
    const struct p9_sdio_stats *s = &p9_sdio_stats;
    static uchar shown[NETS_MAX];
    int rows = LINES - 3;
    fmt(l[0], LINE_LEN, "CFG NET SEEN %d N%d R%lu S%lu T%lu", s_cfg_seen, s_nets,
        (unsigned long)s_records, (unsigned long)s_scans, (unsigned long)secs());
    fmt(l[1], LINE_LEN, "SD N%lu E%lu I%lu P%lu", (unsigned long)s->cmds, (unsigned long)s->errors,
        (unsigned long)s->cardintrs, (unsigned long)s->polls);
    fmt(l[2], LINE_LEN, "MAC %02X%02X%02X%02X%02X%02X CC%c A%lu", s_edev->ea[0], s_edev->ea[1],
        s_edev->ea[2], s_edev->ea[3], s_edev->ea[4], s_edev->ea[5],
        s_cc_state < 0 ? '-' : s_cc_state ? '1' : '0', (unsigned long)s_rearms);
    if (p9_fatal || s_scan_msg) {
        put(l[LINES - 1], LINE_LEN, p9_fatal ? p9_fatal : s_last);
        rows--;
    }
    memset(shown, 0, sizeof shown);
    for (int r = 0; r < rows; r++) {
        int best = -1;
        for (int i = 0; i < s_nets; i++)
            if (!shown[i] && (best < 0 || s_net[i].rssi > s_net[best].rssi)) best = i;
        if (best < 0) break;
        shown[best] = 1;
        const struct net *n = &s_net[best];
        char name[SSID_MAX + 1];
        int hidden = 1;
        for (int i = 0; i < n->ssid_len; i++) if (n->ssid[i]) hidden = 0;
        if (hidden) strcpy(name, "(HIDDEN)");
        else { memcpy(name, n->ssid, n->ssid_len); name[n->ssid_len] = 0; }
        fmt(l[3 + r], LINE_LEN, "%-17.17s %2d %4d %s", name, n->chan, n->rssi, s_sec_name[n->sec]);
    }
}

#ifdef WIFI_JOIN
/* ── step 3: the join and the address ───────────────────────────────────────────────── */
/* The firmware's events, as the driver's reader saw them last (pitrex_event below). */
enum { EV_SET_SSID = 0, EV_AUTH = 3, EV_DEAUTH = 5, EV_DEAUTH_IND = 6, EV_ASSOC = 7,
       EV_DISASSOC_IND = 12, EV_LINK = 16, EV_PSK_SUP = 46, EV_MAX = 48,
       PSK_SUP_KEYED = 6 };                 /* the status that says the handshake is done */
static struct { uchar seen; long status, reason; int flags; } s_ev[EV_MAX];
static char s_join[LINE_LEN] = "WAIT";

int pitrex_event(long event, long status, long reason, int flags)
{
    if (event >= 0 && event < EV_MAX) {
        s_ev[event].seen = 1;
        s_ev[event].status = status;
        s_ev[event].reason = reason;
        s_ev[event].flags = flags;
        s_dirty = 1;
    }
    return event == EV_PSK_SUP;             /* (the driver would print it as an error) */
}

/* an event's status as text: "-" until it has been seen */
static const char *ev_text(int e, int reason)
{
    static char t[4][12];
    static unsigned at;
    char *o = t[at++ & 3];
    if (!s_ev[e].seen) return "-";
    snprintf(o, sizeof t[0], "%ld", reason ? s_ev[e].reason : s_ev[e].status);
    return o;
}

static void build_net(char l[LINES][LINE_LEN])
{
    const struct p9_sdio_stats *s = &p9_sdio_stats;
    static const char *const dhcp[] = { "IDLE", "DISCOVER", "REQUEST", "BOUND" };
    fmt(l[0], LINE_LEN, TITLE " T%lu", (unsigned long)secs());
    fmt(l[1], LINE_LEN, "NET %s CH%d %dDBM", s_sec_name[s_cfg_net.sec], s_cfg_net.chan, s_cfg_net.rssi);
    fmt(l[2], LINE_LEN, "JOIN %s", s_join);
    fmt(l[3], LINE_LEN, "ST %s", s_stage);
    /* S set-ssid, A auth, C assoc, P supplicant (6 = keys in), L link flags, D deauth reason */
    fmt(l[4], LINE_LEN, "EV S%s A%s C%s P%s L%s D%s", ev_text(EV_SET_SSID, 0), ev_text(EV_AUTH, 0),
        ev_text(EV_ASSOC, 0), ev_text(EV_PSK_SUP, 0),
        s_ev[EV_LINK].seen ? (s_ev[EV_LINK].flags & 1 ? "UP" : "DN") : "-",
        s_ev[EV_DEAUTH_IND].seen ? ev_text(EV_DEAUTH_IND, 1) : ev_text(EV_DISASSOC_IND, 1));
    fmt(l[5], LINE_LEN, "DHCP %s D%lu O%lu R%lu A%lu N%lu", dhcp[net.state], (unsigned long)net.tx_discover,
        (unsigned long)net.rx_offer, (unsigned long)net.tx_request, (unsigned long)net.rx_ack, (unsigned long)net.rx_nak);
    if (net.state == NET_BOUND) {
        fmt(l[6], LINE_LEN, "IP %d.%d.%d.%d", net.ip[0], net.ip[1], net.ip[2], net.ip[3]);
#ifdef WIFI_LOAD
        {
            static const char *const st[] = { "SEND AN IMAGE", "RECEIVING", "STARTING", "TOO BIG", "BAD CRC", "CORE 1 BUSY" };
            fmt(l[7], LINE_LEN, "%s %lu/%lu", st[load.status], (unsigned long)load.got, (unsigned long)load.total);
        }
#else
        fmt(l[7], LINE_LEN, "GW %d.%d.%d.%d", net.gw[0], net.gw[1], net.gw[2], net.gw[3]);
#endif
    }
    fmt(l[8], LINE_LEN, "RX%lu TX%lu ARP%lu PING%lu E%lu", (unsigned long)net.rx_frames, (unsigned long)net.tx_frames,
        (unsigned long)net.rx_arp, (unsigned long)net.rx_ping, (unsigned long)s->errors);
    put(l[9], LINE_LEN, p9_fatal ? p9_fatal : s_last);
}
#endif

/* builds the lines and shows one frame; any process may call it */
static void draw(void)
{
    static char l[LINES][LINE_LEN];
    memset(l, 0, sizeof l);
    if (s_mode == MODE_SCAN) build_scan(l);
#ifdef WIFI_JOIN
    else if (s_mode == MODE_NET) build_net(l);
#endif
    else build_bringup(l);
    uvm2_draw_intensity(BRIGHT);
    for (int i = 0; i < LINES; i++)
        if (l[i][0]) uvm2_print_text(LEFT, TOP_Y - i * STEP, l[i], SCALE, BRIGHT);
    uvm2_frame_end();
    uvm2_frame_begin();
    s_dirty = 0;
}

/* ── what the driver's layer tells us (p9_hooks) ────────────────────────────────────── */
static void on_stage(const char *what, const char *detail)
{
    snprintf(s_stage, sizeof s_stage, "%s %s", what, detail);
    s_first[0] = 0;
    s_progress_at = 0;
    p9_kick();
    draw();
}

static void on_log(const char *line)
{
    if (!strncmp(line, "ether4330: ", 11)) line += 11;
    if (!strncmp(line, "chip ", 5) || !strncmp(line, "addr ", 5) || !strncmp(line, "firmware ready", 14)) {
        snprintf(s_info, sizeof s_info, "%s", line);
    } else {
        if (!s_first[0]) snprintf(s_first, sizeof s_first, "%s", line);
        snprintf(s_last, sizeof s_last, "%s", line);
        if (s_mode == MODE_SCAN) s_scan_msg = 1;
    }
    s_dirty = 1;
}

static void on_progress(const char *file, unsigned pass, ulong off, ulong len)
{
    const char *ext = strrchr(file, '.');
    if (off != 0 && off < s_progress_at + PROGRESS_STEP && off < len) return;
    s_progress_at = off;
    /* pass 1 writes the file to the chip, pass 2 reads it back and compares */
    snprintf(s_stage, sizeof s_stage, "%s P%u %lu/%lu", ext ? ext + 1 : file, pass, off, len);
    draw();
}

static ulong le32(const uchar *p) { return p[0] | p[1] << 8 | p[2] << 16 | (ulong)p[3] << 24; }
static uint  le16(const uchar *p) { return (uint)(p[0] | p[1] << 8); }

/* the tagged element `tag` in [p, ep), or null (ether4330.c's gettlv) */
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

/* One escan event's payload: buflen[4] version[4] sync_id[2] bss_count[2], then one
 * network's record when bss_count is not 0; bss_count 0 is the end of a scan. The record's
 * offsets are the ones ether4330.c's own (Plan 9) addscan reads. */
enum { BSS_BSSID = 8, BSS_CAP = 16, BSS_SSID_LEN = 18, BSS_SSID = 19, BSS_CHANSPEC = 72,
       BSS_RSSI = 78, BSS_IE_OFF = 0x74, BSS_IE_LEN = 0x78, BSS_MIN = 0x7C, CAP_PRIVACY = 0x10 };

static void on_scan(const uchar *p, long len)
{
    static const uchar wpa_oui[4] = { 0x00, 0x50, 0xf2, 0x01 };
    if (len < 12 || le32(p) > (ulong)len) return;
    const uint nbss = le16(p + 10);
    p += 12;
    len -= 12;
    if (nbss == 0) { s_scans++; s_last_scan_ms = p9_ms(); s_dirty = 1; return; }
    if (len < BSS_MIN) return;
    s_records++;

    struct net n;
    memset(&n, 0, sizeof n);
    n.ssid_len = p[BSS_SSID_LEN] <= SSID_MAX ? p[BSS_SSID_LEN] : SSID_MAX;
    memcpy(n.ssid, p + BSS_SSID, n.ssid_len);
    memcpy(n.bssid, p + BSS_BSSID, 6);
    n.chan = (uchar)(le16(p + BSS_CHANSPEC) & 0xFF);
    n.rssi = (short)le16(p + BSS_RSSI);
    n.sec = (le16(p + BSS_CAP) & CAP_PRIVACY) ? SEC_WEP : SEC_OPEN;
    const ulong ie_off = le32(p + BSS_IE_OFF), ie_len = le32(p + BSS_IE_LEN);
    if (ie_len > 0 && ie_off <= (ulong)len && ie_len <= (ulong)len - ie_off) {
        const uchar *t = p + ie_off, *et = t + ie_len;
        int wpa = 0;
        for (const uchar *v = t; (v = tlv(v, et, 0xdd)) != 0; v += 2 + v[1])
            if (v[1] > 4 && !memcmp(v + 2, wpa_oui, 4)) { wpa = 1; break; }
        if (tlv(t, et, 0x30)) n.sec = SEC_WPA2;
        else if (wpa) n.sec = SEC_WPA;
    }
    if (s_cfg_ssid_len > 0 && n.ssid_len == s_cfg_ssid_len && !memcmp(n.ssid, s_cfg_ssid, n.ssid_len))
    {
        if (!s_cfg_seen || n.rssi > s_cfg_net.rssi) s_cfg_net = n;
        s_cfg_seen = 1;
    }

    /* one row per NAME: the strongest of its access points */
    int at = -1, weakest = 0;
    for (int i = 0; i < s_nets; i++) {
        if (s_net[i].ssid_len == n.ssid_len && !memcmp(s_net[i].ssid, n.ssid, n.ssid_len)) { at = i; break; }
        if (s_net[i].rssi < s_net[weakest].rssi) weakest = i;
    }
    if (at >= 0) {
        if (!memcmp(s_net[at].bssid, n.bssid, 6) || n.rssi > s_net[at].rssi) s_net[at] = n;
    } else if (s_nets < NETS_MAX) {
        s_net[s_nets++] = n;
    } else if (n.rssi > s_net[weakest].rssi) {
        s_net[weakest] = n;
    }
    s_dirty = 1;
}

/* ── the card, before the chip takes its controller ─────────────────────────────────── */

/* the value of `key=` at the start of a line: copied (at most max bytes), its length
 * returned; -1 if the key is not there */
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

static void read_cfg(void)
{
    static char text[CFG_MAX + 1];
    uchar cc[2] = { 0, 0 };
    uvm2_sd_file f = {0};
    if (!uvm2_sd_open(CFG_PATH, &f)) return;
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
    uvm2_sd_close(&f);
    text[n] = 0;
    s_cfg_ssid_len = cfg_get(text, "ssid", s_cfg_ssid, SSID_MAX);
    if (s_cfg_ssid_len > SSID_MAX) s_cfg_ssid_len = SSID_MAX;
#ifdef WIFI_JOIN
    s_cfg_pass_len = cfg_get(text, "password", s_cfg_pass, PASS_MAX);
#else
    s_cfg_pass_len = cfg_get(text, "password", 0, 0);    /* its length only: not kept */
#endif
    if (cfg_get(text, "country", cc, 2) == 2 && cc[0] >= 'A' && cc[0] <= 'Z' && cc[1] >= 'A' && cc[1] <= 'Z') {
        s_cfg_cc[0] = (char)cc[0];
        s_cfg_cc[1] = (char)cc[1];
    }
    memset(text, 0, sizeof text);       /* the file's text does not stay in memory */
}

static void read_file(struct fw_file *w)
{
    static uvm2_sd_file f;
    char path[64];
    snprintf(path, sizeof path, FW_DIR "%s", w->name);
    memset(&f, 0, sizeof f);
    if (!uvm2_sd_open(path, &f)) {
        snprintf(path, sizeof path, "/" FW_DIR "%s", w->name);
        memset(&f, 0, sizeof f);
        if (!uvm2_sd_open(path, &f)) return;
    }
    const uint32_t total = f.len;
    uchar *buf = total ? malloc(total + 4u) : 0;
    uint32_t got = 0;
    while (buf && got < total) {
        const uint32_t n = uvm2_sd_next(&f, buf + got, total - got);
        if (n == 0) break;
        got += n;
    }
    uvm2_sd_close(&f);
    if (!buf || got != total) { free(buf); return; }
    w->data = buf;
    w->len = total;
}

/* ── the driver's process ───────────────────────────────────────────────────────────── */
static int never(void *a) { (void)a; return 0; }

#ifdef WIFI_JOIN
void p9_wifi_join(Ether *edev, char *ssid, uchar *pass, int passlen, int wsec, int wpaauth);

static void send_frame(const uint8_t *f, int len)
{
    Block *b = allocb((size_t)len);
    memcpy(b->wp, f, (size_t)len);
    b->wp += len;
    qpass(s_edev->oq, b);
    s_edev->transmit(s_edev);
}
static void on_frame(const uchar *f, long len) { net_rx(f, len); }

/* Joins the configured network and keeps the address alive. Does not return. */
static void net_run(Rendez *r)
{
    enum { WSEC_NONE = 0, WSEC_TKIP_AES = 6, AUTH_OPEN = 0, AUTH_WPA_PSK = 0x04, AUTH_WPA2_PSK = 0x80,
           KEYED_WAIT_MS = 8000, POLL_MS = 5 };
    const int sec = s_cfg_net.sec;
    s_last[0] = 0;
    s_mode = MODE_NET;
    net_init(s_edev->ea, send_frame);
    p9_hooks.frame = on_frame;
    if (waserror()) {
        memset(s_cfg_pass, 0, sizeof s_cfg_pass);
        snprintf(s_join, sizeof s_join, "FAIL");
        snprintf(s_last, sizeof s_last, "%s", up->errstr ? up->errstr : "?");
        s_dirty = 1;
        for (;;) tsleep(r, never, 0, 1000);
    }
    if (sec == SEC_WEP) error("WEP networks are not joined");
    if (sec != SEC_OPEN && (s_cfg_pass_len < 8 || s_cfg_pass_len > 63))
        error("password must be 8 to 63 characters");
    snprintf(s_join, sizeof s_join, "JOINING");
    s_dirty = 1;
    p9_wifi_join(s_edev, (char *)s_cfg_ssid, s_cfg_pass, sec == SEC_OPEN ? 0 : s_cfg_pass_len,
                 sec == SEC_OPEN ? WSEC_NONE : WSEC_TKIP_AES,
                 sec == SEC_OPEN ? AUTH_OPEN : sec == SEC_WPA2 ? AUTH_WPA2_PSK : AUTH_WPA_PSK);
    memset(s_cfg_pass, 0, sizeof s_cfg_pass);
    if (sec != SEC_OPEN) {
        /* associated; the keys come with the supplicant's own event */
        snprintf(s_join, sizeof s_join, "HANDSHAKE");
        s_dirty = 1;
        const uint32_t t0 = p9_ms();
        while (!(s_ev[EV_PSK_SUP].seen && s_ev[EV_PSK_SUP].status == PSK_SUP_KEYED)) {
            if (s_ev[EV_DEAUTH_IND].seen || s_ev[EV_DISASSOC_IND].seen) error("thrown out: wrong password?");
            if ((uint32_t)(p9_ms() - t0) > KEYED_WAIT_MS) break;   /* ask for an address anyway */
            tsleep(r, never, 0, 50);
        }
    }
    snprintf(s_join, sizeof s_join, "%s", s_ev[EV_PSK_SUP].status == PSK_SUP_KEYED || sec == SEC_OPEN ? "OK" : "NO KEY EVENT");
    net_start(p9_ms());
#ifdef WIFI_LOAD
    load_init();
#endif
    for (;;) {
        net_poll(p9_ms());
        tsleep(r, never, 0, POLL_MS);
    }
}
#endif

static void worker(void *arg)
{
    static Rendez r;
    static char cmd[24];
    (void)arg;
    if (waserror()) {
        snprintf(s_last, sizeof s_last, "FAIL %s", up->errstr ? up->errstr : "?");
        s_mode = MODE_FAILED;
        s_dirty = 1;
        return;
    }
    on_stage("DRIVER", "PROBE");
    s_edev = p9_ether_probe();
    if (s_edev == 0) error("no driver registered");
    on_stage("ATTACH", "");
    s_edev->attach(s_edev);
    on_stage("ATTACHED", "");
    if (s_cfg_cc[0] != '-') {
        on_stage("COUNTRY", s_cfg_cc);
        if (!waserror()) {
            snprintf(cmd, sizeof cmd, "country %s", s_cfg_cc);
            s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
            poperror();
            s_cc_state = 1;
        } else
            s_cc_state = 0;         /* refused: the scan goes on with the firmware's own */
    }
    on_stage("SCAN", "START");
    snprintf(cmd, sizeof cmd, "escan %d", SCAN_SECS);
    s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
    poperror();
    s_last_scan_ms = p9_ms();
    s_scan_msg = 0;
    s_mode = MODE_SCAN;
    s_dirty = 1;
#ifdef WIFI_JOIN
    {
        /* the list, until the configured network has been seen and that scan has ended */
        enum { SEEN_WAIT_MS = 30000, SETTLE_MS = 500 };
        const uint32_t t0 = p9_ms();
        if (s_cfg_ssid_len <= 0) error("no ssid in config/wifi.cfg");
        while (!(s_cfg_seen && s_scans > 0)) {
            if ((uint32_t)(p9_ms() - t0) > SEEN_WAIT_MS) error("configured network not seen in 30 s");
            tsleep(&r, never, 0, 100);
        }
        snprintf(cmd, sizeof cmd, "escan 0");
        s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
        tsleep(&r, never, 0, SETTLE_MS);
        net_run(&r);
    }
#endif
    /* The driver's timer stops scanning for good the first time a scan fails to start.
     * If none has completed for REARM_MS, ask again (line 2's A counts these). */
    for (;;) {
        tsleep(&r, never, 0, 1000);
        if (p9_fatal || (uint32_t)(p9_ms() - s_last_scan_ms) < REARM_MS) continue;
        s_last_scan_ms = p9_ms();
        s_rearms++;
        if (!waserror()) {
            s_edev->ctl(s_edev, cmd, (long)strlen(cmd));
            poperror();
        }
    }
}

/* Back to the menu: the card's controller back as it was, or the menu cannot read its list
 * (Zero 1, 2026-12-18: "ERROR! 1"). The WiFi driver's processes only run inside p9_yield, so
 * no SDIO command is half done here. */
void uvm2_pitrex_leaving(void) { sdio_card_back(); }

int main(void)
{
    uint32_t last_draw = 0;
#ifdef WIFI_LOAD
    load_mark_main();
#endif
    s_t0_us = uvm2_now_us();
    snprintf(s_stage, sizeof s_stage, "READ CARD");
    draw();                             /* (the runtime has the first frame open already) */
#ifdef WIFI_LOAD
    load_mark_drawn();
#endif

    read_cfg();                         /* the card first: the chip takes its controller away */
    for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++) {
        read_file(&s_fw[i]);
        draw();
    }
    s_pin_fsel = sdio_gpio_fsel(WL_ON_PIN);
    s_pin_level = sdio_gpio_level(WL_ON_PIN);
    sdio_card_keep();                   /* the menu gets it back (uvm2_pitrex_leaving) */

    p9_proc_init();
    p9_hooks.log = on_log;
    p9_hooks.stage = on_stage;
    p9_hooks.progress = on_progress;
    p9_hooks.scan = on_scan;

    if (!s_fw[0].data || !s_fw[1].data || !s_fw[2].data) {
        /* line 1's three sizes say which one is 0 */
        snprintf(s_last, sizeof s_last, "FAIL FIRMWARE FILE NOT READ");
        s_mode = MODE_FAILED;
    } else {
        for (unsigned i = 0; i < sizeof s_fw / sizeof s_fw[0]; i++)
            p9_file_add(s_fw[i].name, s_fw[i].data, s_fw[i].len);
#ifdef UVM2_DUAL_CORE
        if (s_pin_fsel != FSEL_OUTPUT || !s_pin_level) {
#else
        /* ONE CORE (the first Zero): always. A program before this one may have left the chip
         * on and half set up, and then it does not answer the start (2026-12-18, twice in a
         * row: "no response to sdio access" until the board was switched off). */
        {
#endif
            /* nobody switched the chip on: do it (off, then on, as step 1 did) */
            snprintf(s_stage, sizeof s_stage, "WL ON DRIVEN");
            sdio_gpio_out(WL_ON_PIN, 0); delay(50);
            sdio_gpio_out(WL_ON_PIN, 1); delay(250);
        }
        p9_spawn("wifi", worker, 0);
    }

    for (;;) {
        p9_yield();                     /* the driver's processes, one turn each */
#ifdef WIFI_LOAD
        /* a received image: started once its answer has had time to leave */
        if (load.ready && (uint32_t)(uvm2_now_us() / 1000u - load.ready_ms) > 300u) {
            draw();
            load_launch();
        }
#endif
        if (p9_fatal && s_mode == MODE_BRINGUP) {
            snprintf(s_last, sizeof s_last, "FAIL %s", p9_fatal);
            s_mode = MODE_FAILED;
        }
        /* While the chip comes up a frame costs the driver up to a frame's time per turn,
         * so one is drawn when something changed or IDLE_DRAW_MS passed (core 1 keeps
         * showing the last one). Once it is over, every frame. */
        const uint32_t now = p9_ms();
#ifdef UVM2_DUAL_CORE
        const int every_frame = s_mode != MODE_BRINGUP && s_mode != MODE_NET;
#else
        /* ONE CORE (the first Zero): nobody shows the last frame again in between, so a frame
         * every IDLE_DRAW_MS is a screen lit a fifth of the time (Zero 1, 2026-12-18: joined,
         * an address, and the screen flickering hard). Every frame once the chip is up; the
         * driver gets one turn a frame, which a joined network idling needs and no more. */
        const int every_frame = s_mode != MODE_BRINGUP;
#endif
        if (every_frame || s_dirty || (uint32_t)(now - last_draw) >= IDLE_DRAW_MS) {
            draw();
            last_draw = now;
        }
    }
}
