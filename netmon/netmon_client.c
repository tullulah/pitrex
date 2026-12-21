/* netmon_client.c — see netmon_client.h. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "uvm2_pitrex_cpu.h"
#include "uvm2_pitrex.h"
#include "baremetal/pi_support.h"
#include "baremetal/globalVars.h"
#include "uvm2_sd.h"
#include "sdio.h"
#include "sdmux.h"
#include "netmon_client.h"
#ifdef NETMON_LOCAL
#include "local.h"
#include "uvm2_pitrex_sound.h"
#include "uvm2_pitrex_pad.h"
#endif

uint32_t uvm2_now_us(void);
/* (FatFs's own types, written out: its header is not the same file in every program's tree) */
typedef unsigned char DSTATUS, BYTE;
enum { STA_NOINIT = 1 };
DSTATUS __real_disk_initialize(BYTE drv);               /* the board library's card driver (sd.c), on the first controller */
DSTATUS __real_disk_status(BYTE drv);

#ifdef NETMON_LOCAL
#define MONITOR_FILE "piZero1/netmon.bin"
#else
#define MONITOR_FILE "piZero2/netmon.bin"
#endif
#define CFG_FILE     "config/wifi.cfg"
/* the chip's files by board: the Zero 2 W's 43436 (its Bluetooth calls itself BCM43430B0),
 * the Zero W's 43430 rev 1 (BCM43430A1); the name the chip gives itself, bt.c */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define WIFI_FW       "wifi/brcmfmac43436-sdio"
#define WIFI_FW_ALT   "wifi/brcmfmac43430-sdio"   /* (a Zero 2 W with the other chip: netmon.h, file_alt) */
#define BT_PATCH_NAME "BCM43430B0"
#define BT_PATCH_ALT  "BCM43430A1"
#else
#define WIFI_FW       "wifi/brcmfmac43430-sdio"
#define WIFI_FW_ALT   "wifi/brcmfmac43436-sdio"
#define BT_PATCH_NAME "BCM43430A1"
#define BT_PATCH_ALT  "BCM43430B0"
#endif
/* a pairing's key belongs to the two devices that made it: one card used in both boards keeps
 * each board's own, or pairing on one would undo the other's */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define BT_CFG_FILE   "config/bt.cfg"
#else
#define BT_CFG_FILE   "config/bt_zero1.cfg"
#endif
#define CFG_MAX      512
#define CORE2_MAILBOX_SET (*(volatile uint32_t *)(0x4000008Cu + 0x10u * 2u))    /* the Pi's start-up stub jumps to what is written here */
#define CORE2_MAILBOX     (*(volatile uint32_t *)(0x400000CCu + 0x10u * 2u))
enum { REJOIN_AFTER_US = 3000000, REJOIN_EVERY_US = 20000000 };
/* a join that has not ended after this is taken as stuck, and started again (the console came
 * up some mornings with WiFi at CONNECTING for good, or FAILED, and never tried again until it
 * was asked by hand, 2026-12-21). A whole join, chip and DHCP, takes 3-6 s when it works. */
enum { JOIN_STUCK_US = 45000000 };
enum { CLOCK_ID_EMMC = 1, CLOCK_ID_UART = 2, CLOCK_ID_CORE = 4, PROGRAM_ADDR = 0x8000 };

char netmon_client_error[64];
/* What says "this image shares the board with the monitor" to whoever is about to start it
 * (netmon_image_aware). In every image that links this file: netmon_poll reads it. */
const char netmon_client_mark[] = "NETMON-CLIENT-1";
static const char *volatile s_mark = netmon_client_mark;     /* (volatile: so the compiler cannot fold the read away, and the text with it) */

static void wait_us(uint32_t us) { for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < us; ) { } }
static int fail(const char *why) { snprintf(netmon_client_error, sizeof netmon_client_error, "%s", why); return 0; }

#ifdef NETMON_LOCAL
/* ── THE FIRST ZERO: the monitor is resident here too, but it is called (local.h): an order
 * is taken the moment it is given, and it runs in this program's netmon_poll. ── */
/* Alive: its table, its image, and, with a radio on, a board that has not started again
 * since the last turn. RAM outlives a reset of the board and the rest does not: the
 * radio's pins are inputs again, and the system timer is far from where the turn left it. */
int netmon_alive(void)
{
    enum { PIN_WL_ON = 41, PIN_BT_ON = 45, FSEL_OUT = 1, TURN_AGE_US = 60000000 };
    const struct netmon_local_state *s = NETMON_LOCAL_STATE;
    if (NETMON->magic != NETMON_MAGIC || NETMON_IMAGE->magic != NETMON_ENTRY_MAGIC) return 0;
    if (s->alive != NETMON_LOCAL_ALIVE) return 1;
    if ((s->want & NETMON_ORDER_WIFI) && sdio_gpio_fsel(PIN_WL_ON) != FSEL_OUT) return 0;
    if ((s->want & NETMON_ORDER_BT) && sdio_gpio_fsel(PIN_BT_ON) != FSEL_OUT) return 0;
    return (uint32_t)(uvm2_now_us() - s->seen_us) < TURN_AGE_US;
}

/* the image's bytes out of the data cache, and nothing older where instructions are fetched
 * from. (Invalidated four times, then eleven nops: ARM1176 erratum 411920) */
static void to_memory(uintptr_t p, uint32_t n)
{
    enum { LINE = 32 };
    for (uintptr_t a = p & ~(uintptr_t)(LINE - 1u); a < p + n; a += LINE) __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a));
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4\n\t"
                     "mcr p15, 0, %0, c7, c5, 0\n\tmcr p15, 0, %0, c7, c5, 0\n\tmcr p15, 0, %0, c7, c5, 0\n\tmcr p15, 0, %0, c7, c5, 0\n\t"
                     "nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\t"
                     "mcr p15, 0, %0, c7, c5, 6\n\tmcr p15, 0, %0, c7, c10, 4\n\tmcr p15, 0, %0, c7, c5, 4" :: "r"(0) : "memory");
}
static int read_image(void)
{
    uvm2_sd_file f = {0};
    uint32_t got = 0, k;
    if (!uvm2_sd_open(MONITOR_FILE, &f)) return fail("no " MONITOR_FILE " on the card");
    memset((void *)NETMON_BASE, 0, sizeof(struct netmon_table));
    while (got < f.len && got < NETMON_LIMIT - NETMON_ENTRY && (k = uvm2_sd_next(&f, (unsigned char *)NETMON_ENTRY + got, f.len - got)) != 0) got += k;
    uvm2_sd_close(&f);
    if (got != f.len || got < 1024u || NETMON_IMAGE->magic != NETMON_ENTRY_MAGIC) return fail(MONITOR_FILE " did not read");
    to_memory(NETMON_ENTRY, got);
    return 1;
}
/* With no radio on, the image is read again: nothing of it is in use, and whatever ran since
 * may have had its memory. */
int netmon_start(void)
{
    if (netmon_alive() && NETMON_LOCAL_STATE->alive == NETMON_LOCAL_ALIVE) return 1;
    NETMON->magic = 0;
    if (!read_image()) return 0;
    NETMON_IMAGE->init();
    UVM2_PITREX_SOUND->on = 0;
    UVM2_PITREX_PAD->on = 0;
    NETMON->magic = NETMON_MAGIC;
    return 1;
}
static void take(void) { NETMON_IMAGE->take(); }
/* Both radios off and the card back: for a program that knows nothing of this. */
void netmon_quit(void)
{
    if (!netmon_alive()) { UVM2_PITREX_SOUND->on = 0; UVM2_PITREX_PAD->on = 0; return; }
    netmon_stop();
    netmon_bt(0, 1);
}
/* Another program that links this is about to start: the radios stay on, and the serial port
 * is put where that start does not reach it (bt.c). */
void netmon_park(void) { if (netmon_alive()) NETMON_IMAGE->park(); }
/* (the SDK's hook: this program is going back to the menu, which links this) */
void uvm2_pitrex_leaving(void) { netmon_park(); }
int netmon_reload(void) { netmon_quit(); return netmon_start(); }

/* THE BOARD LIBRARY'S CONSOLE IS SILENT: it prints on the serial port Bluetooth is behind. */
void __wrap_RPI_AuxUartWrite(char c) { (void)c; }
#else
int netmon_alive(void)
{
    if (NETMON->magic != NETMON_MAGIC) return 0;
    const uint32_t b = NETMON->beat;
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < 50000u; ) if (NETMON->beat != b) return 1;
    return 0;
}

/* this core's cached copy of [p, p+n) written to memory: core 2 starts with no caches */
static void to_memory(uintptr_t p, uint32_t n)
{
    for (uintptr_t a = p & ~(uintptr_t)63u; a < p + n; a += 64) __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a));
    __asm__ volatile("dsb\n isb");
}

/* piZero2/netmon.bin read to its place. Core 2 is not in it: never started, or parked. */
static int read_image(void)
{
    uvm2_sd_file f = {0};
    uint32_t got = 0, k;
    if (!uvm2_sd_open(MONITOR_FILE, &f)) return fail("no " MONITOR_FILE " on the card");
    memset((void *)NETMON_BASE, 0, sizeof(struct netmon_table));
    while (got < f.len && got < NETMON_LIMIT - NETMON_ENTRY && (k = uvm2_sd_next(&f, (unsigned char *)NETMON_ENTRY + got, f.len - got)) != 0) got += k;
    uvm2_sd_close(&f);
    if (got != f.len || got < 1024u) return fail(MONITOR_FILE " did not read");
    to_memory(NETMON_BASE, sizeof(struct netmon_table));
    to_memory(NETMON_ENTRY, got);
    return 1;
}
static int came_up(void)
{
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < 500000u; ) if (NETMON->magic == NETMON_MAGIC) break;
    return netmon_alive() ? 1 : fail("core 2 did not start the monitor");
}

int netmon_start(void)
{
    if (netmon_alive()) return 1;
    NETMON->magic = 0;                  /* (there but still: what a reset without a power-off leaves) */
    if (CORE2_MAILBOX != 0u) return fail("core 2 is not waiting to be started");
    if (!read_image()) return 0;
    CORE2_MAILBOX_SET = NETMON_ENTRY;
    __asm__ volatile("dsb\n sev");
    return came_up();
}

/* The monitor's image again from the card (a new one was written there), with core 2
 * waiting outside it meanwhile. The network is down after it: netmon_go brings it back. */
int netmon_reload(void)
{
    struct netmon_table *t = NETMON;
    if (!netmon_alive()) return netmon_start();
    netmon_stop();
    t->order = NETMON_ORDER_PARK;
    const uint32_t n = ++t->order_n;
    for (const uint32_t t0 = uvm2_now_us(); t->magic == NETMON_MAGIC && (uint32_t)(uvm2_now_us() - t0) < 1000000u; ) { }
    (void)n;
    if (t->magic == NETMON_MAGIC) return fail("the monitor did not leave its image");
    if (!read_image()) return 0;        /* (core 2 stays parked: the next reload finds it there) */
    *(volatile uint32_t *)NETMON_PARK_GO = 1;
    return came_up();
}
#endif

/* ── config/wifi.cfg: lines of key=value ── */
static int cfg_get(const char *text, const char *key, char *out, int max)
{
    const size_t kl = strlen(key);
    for (const char *p = text; *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            int n = 0;
            for (p += kl + 1; *p && *p != '\n' && *p != '\r'; p++, n++) if (out && n < max) out[n] = *p;
            return n;
        }
        while (*p && *p != '\n') p++;
        if (*p) p++;
    }
    return -1;
}
/* The file whole. It holds the password: the caller wipes it. */
static uint32_t cfg_text_max(const char *file, char *text, uint32_t max)
{
    static uvm2_sd_file f;
    memset(&f, 0, sizeof f);
    if (!uvm2_sd_open(file, &f)) { text[0] = 0; return 0; }
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, max);
    uvm2_sd_close(&f);
    text[n] = 0;
    return n;
}
static uint32_t cfg_text_of(const char *file, char *text) { return cfg_text_max(file, text, CFG_MAX); }
static uint32_t cfg_text(char *text) { return cfg_text_of(CFG_FILE, text); }

int netmon_autoconnect(void)
{
    static char text[CFG_MAX + 1];
    char v[5] = { 0 };
    cfg_text(text);
    const int n = cfg_get(text, "autoconnect", v, 4);
    memset(text, 0, sizeof text);
    return (n == 4 && !memcmp(v, "true", 4)) || (n == 1 && v[0] == '1');
}

int netmon_set_autoconnect(int on)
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
    const int w = uvm2_sd_write(CFG_FILE, (const unsigned char *)out, o);
    memset(text, 0, sizeof text);
    memset(out, 0, sizeof out);
    return w;
}

/* What the WiFi side needs in the table before it is asked for: the chip's files, the
 * network's name and password, and the card off the controller the radio takes. */
static int fill_wifi(struct netmon_table *t)
{
    static const char *const names[2 * NETMON_FILES] = { WIFI_FW ".bin", WIFI_FW ".txt", WIFI_FW ".clm_blob",
                                                         WIFI_FW_ALT ".bin", WIFI_FW_ALT ".txt", WIFI_FW_ALT ".clm_blob" };
    static uint8_t *files[2 * NETMON_FILES];
    static uint32_t lens[2 * NETMON_FILES];
    static char text[CFG_MAX + 1];
    for (int i = 0; i < 2 * NETMON_FILES; i++) {
        if (files[i]) continue;
        uvm2_sd_file f = {0};
        if (!uvm2_sd_open(names[i], &f)) {
            if (i >= NETMON_FILES) continue;            /* (the other chip's: only if the card has them) */
            return fail("the chip's files are not in wifi/");
        }
        uint8_t *buf = malloc(f.len + 4u);
        uint32_t got = 0, k;
        while (buf && got < f.len && (k = uvm2_sd_next(&f, buf + got, f.len - got)) != 0) got += k;
        uvm2_sd_close(&f);
        if (!buf || got != f.len) { free(buf); return fail("the chip's files did not read"); }
        files[i] = buf; lens[i] = got;
    }
    cfg_text(text);
    memset(t->ssid, 0, sizeof t->ssid); memset(t->pass, 0, sizeof t->pass); memset(t->country, 0, sizeof t->country);
    const int sl = cfg_get(text, "ssid", t->ssid, (int)sizeof t->ssid - 1);
    const int pl = cfg_get(text, "password", t->pass, (int)sizeof t->pass);
    cfg_get(text, "country", t->country, 2);
    memset(text, 0, sizeof text);
    if (sl <= 0 || sl > (int)sizeof t->ssid - 1 || pl > (int)sizeof t->pass) { memset(t->pass, 0, sizeof t->pass); return fail("no network in " CFG_FILE); }
    t->ssid_len = (uint32_t)sl;
    t->pass_len = pl > 0 ? (uint32_t)pl : 0;
    for (int i = 0; i < NETMON_FILES; i++) { t->file[i].data = files[i]; t->file[i].len = lens[i]; }
    for (int i = 0; i < NETMON_FILES; i++) { t->file_alt[i].data = files[NETMON_FILES + i]; t->file_alt[i].len = files[NETMON_FILES + i] ? lens[NETMON_FILES + i] : 0; }
    t->file_alt_magic = NETMON_FILE_ALT_MAGIC;
    const int32_t hz = lib_bcm2835_vc_get_clock_rate(CLOCK_ID_EMMC);
    t->emmc_hz = hz > 0 ? (uint32_t)hz : 100000000u;
    /* the card off the controller the radio is about to take */
    if (!sd_mux_on_sdhost()) {
        sd_mux_capture_sd();
        if (!sd_mux_card_to_sdhost()) { memset(t->pass, 0, sizeof t->pass); return fail("the card did not start on SDHOST"); }
    }
    return 1;
}

/* ── config/bt.cfg: "autostart=true", and the device picked for each role as
 * "controller=aa:bb:cc:dd:ee:ff c Its Name" (c classic, l low energy) and "audio=..." ── */
static int hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static void choice_parse(const char *v, int n, struct netmon_bt_choice *c)
{
    memset(c, 0, sizeof *c);
    if (n < 19) return;
    for (int i = 0; i < 6; i++) {
        const int h = hex(v[i * 3]), l = hex(v[i * 3 + 1]);
        if (h < 0 || l < 0 || (i < 5 && v[i * 3 + 2] != ':')) return;
        c->addr[5 - i] = (uint8_t)(h << 4 | l);
    }
    c->le = v[18] == 'l';
    /* then the link key, 32 hex digits, or "-"; then the name */
    int at = 20;
    if (n >= at + 32 && hex(v[at]) >= 0) {
        for (int i = 0; i < 16; i++) c->key[i] = (uint8_t)(hex(v[at + 2 * i]) << 4 | hex(v[at + 2 * i + 1]));
        c->has_key = 1;
        at += 33;
    } else
        at += 2;
    for (int i = at, k = 0; i < n && k < (int)sizeof c->name - 1; i++) c->name[k++] = v[i];
    c->set = 1;
}
static int choice_print(char *out, const char *key, const struct netmon_bt_choice *c)
{
    if (!c->set) return 0;
    int o = sprintf(out, "%s=%02x:%02x:%02x:%02x:%02x:%02x %c ", key, c->addr[5], c->addr[4], c->addr[3], c->addr[2], c->addr[1], c->addr[0],
                    c->le ? 'l' : 'c');
    if (c->has_key) for (int i = 0; i < 16; i++) o += sprintf(out + o, "%02x", c->key[i]);
    else out[o++] = '-';
    return o + sprintf(out + o, " %s\n", c->name);
}
/* THE KEYS OF DEVICES PAIRED BEFORE ARE KEPT, whichever is picked now: "known0=aa:bb:.. <key>"
 * to "known5". A role holds one device, and its line held the only key: picking the
 * headset in place of the speaker threw the speaker's away, and picking the speaker again
 * was a pairing it refuses unless put in its pairing mode (seen 2026-12-07: "it does
 * not connect by itself"; the log: pairing failed, 05). A pick with no key takes its
 * device's from here; a new key is added, in place of the oldest when all are taken. */
enum { BT_KNOWN = 6, BT_CFG_MAX = 1024 };
struct known { uint8_t used, addr[6], key[16]; };
static void known_read(const char *text, struct known *k)
{
    char key[8] = "known0", v[64];
    memset(k, 0, BT_KNOWN * sizeof *k);
    for (int i = 0; i < BT_KNOWN; i++) {
        key[5] = (char)('0' + i);
        const int n = cfg_get(text, key, v, sizeof v);
        int ok = n >= 17 + 1 + 32;
        for (int j = 0; ok && j < 6; j++) {
            const int h = hex(v[j * 3]), l = hex(v[j * 3 + 1]);
            if (h < 0 || l < 0) ok = 0; else k[i].addr[5 - j] = (uint8_t)(h << 4 | l);
        }
        for (int j = 0; ok && j < 16; j++) {
            const int h = hex(v[18 + 2 * j]), l = hex(v[18 + 2 * j + 1]);
            if (h < 0 || l < 0) ok = 0; else k[i].key[j] = (uint8_t)(h << 4 | l);
        }
        k[i].used = (uint8_t)ok;
    }
    memset(v, 0, sizeof v);
}
static void known_take(struct known *k, const struct netmon_bt_choice *c)      /* a pick's key, into the list */
{
    int at = -1;
    if (!c->set || !c->has_key) return;
    for (int i = 0; i < BT_KNOWN && at < 0; i++) if (k[i].used && !memcmp(k[i].addr, c->addr, 6)) at = i;
    for (int i = 0; i < BT_KNOWN && at < 0; i++) if (!k[i].used) at = i;
    if (at < 0) { memmove(k, k + 1, (BT_KNOWN - 1) * sizeof *k); at = BT_KNOWN - 1; }     /* (the oldest goes) */
    k[at].used = 1; memcpy(k[at].addr, c->addr, 6); memcpy(k[at].key, c->key, 16);
}
static void known_give(const struct known *k, struct netmon_bt_choice *c)      /* a pick without a key: its device's, if kept */
{
    if (!c->set || c->has_key) return;
    for (int i = 0; i < BT_KNOWN; i++)
        if (k[i].used && !memcmp(k[i].addr, c->addr, 6)) { memcpy(c->key, k[i].key, 16); c->has_key = 1; return; }
}
void netmon_bt_config_read(struct netmon_bt_config *c)
{
    static char text[BT_CFG_MAX + 1];
    static struct known k[BT_KNOWN];
    char v[128];
    memset(c, 0, sizeof *c);
    cfg_text_max(BT_CFG_FILE, text, BT_CFG_MAX);
    int n = cfg_get(text, "autostart", v, sizeof v);
    c->autostart = (n == 4 && !memcmp(v, "true", 4)) || (n == 1 && v[0] == '1');
    n = cfg_get(text, "controller", v, sizeof v);
    if (n > 0) choice_parse(v, n > (int)sizeof v ? (int)sizeof v : n, &c->controller);
    n = cfg_get(text, "audio", v, sizeof v);
    if (n > 0) choice_parse(v, n > (int)sizeof v ? (int)sizeof v : n, &c->audio);
    known_read(text, k);
    known_give(k, &c->controller); known_give(k, &c->audio);
    memset(text, 0, sizeof text);       /* (it holds link keys) */
    memset(k, 0, sizeof k);
    memset(v, 0, sizeof v);
}
int netmon_bt_config_write(const struct netmon_bt_config *c)
{
    static char text[BT_CFG_MAX + 1];
    static struct known k[BT_KNOWN];
    char out[BT_CFG_MAX];
    struct netmon_bt_config now = *c;
    cfg_text_max(BT_CFG_FILE, text, BT_CFG_MAX);
    known_read(text, k);
    memset(text, 0, sizeof text);
    known_take(k, &now.controller); known_take(k, &now.audio);
    known_give(k, &now.controller); known_give(k, &now.audio);
    int o = sprintf(out, "autostart=%s\n", now.autostart ? "true" : "false");
    o += choice_print(out + o, "controller", &now.controller);
    o += choice_print(out + o, "audio", &now.audio);
    for (int i = 0; i < BT_KNOWN; i++) {
        if (!k[i].used) continue;
        o += sprintf(out + o, "known%d=%02x:%02x:%02x:%02x:%02x:%02x ", i, k[i].addr[5], k[i].addr[4], k[i].addr[3], k[i].addr[2], k[i].addr[1], k[i].addr[0]);
        for (int j = 0; j < 16; j++) o += sprintf(out + o, "%02x", k[i].key[j]);
        out[o++] = '\n';
    }
    if (NETMON->magic == NETMON_MAGIC) { NETMON->bt_controller = now.controller; NETMON->bt_audio = now.audio; }
    const int w = uvm2_sd_write(BT_CFG_FILE, (const unsigned char *)out, (uint32_t)o);
    memset(out, 0, sizeof out);
    memset(k, 0, sizeof k);
    memset(&now, 0, sizeof now);
    return w;
}

/* What the Bluetooth side needs in the table: its patch file, its port's clock, the picks. */
static void fill_bt(struct netmon_table *t)
{
    static uint8_t *patch[2];
    static uint32_t patch_len[2];
    static const char *const names[2] = { "wifi/" BT_PATCH_NAME ".hcd", "wifi/" BT_PATCH_ALT ".hcd" };
    struct netmon_bt_config c;
    for (int i = 0; i < 2; i++) {
        uvm2_sd_file f = {0};
        if (patch[i] || !uvm2_sd_open(names[i], &f)) continue;
        uint8_t *buf = malloc(f.len + 4u);
        uint32_t got = 0, k;
        while (buf && got < f.len && (k = uvm2_sd_next(&f, buf + got, f.len - got)) != 0) got += k;
        uvm2_sd_close(&f);
        if (buf && got == f.len) { patch[i] = buf; patch_len[i] = got; } else free(buf);
    }
    t->bt_patch = patch[0]; t->bt_patch_len = patch_len[0];
    /* the other chip's (netmon.h): good under file_alt's magic, which fill_wifi sets */
    t->bt_patch_alt = patch[1]; t->bt_patch_alt_len = patch[1] ? patch_len[1] : 0;
    memset(t->bt_patch_name, 0, sizeof t->bt_patch_name); memset(t->bt_patch_alt_name, 0, sizeof t->bt_patch_alt_name);
    strncpy(t->bt_patch_name, BT_PATCH_NAME, sizeof t->bt_patch_name - 1);
    strncpy(t->bt_patch_alt_name, BT_PATCH_ALT, sizeof t->bt_patch_alt_name - 1);
    const int32_t uhz = lib_bcm2835_vc_get_clock_rate(CLOCK_ID_UART);
    t->uart_hz = uhz > 0 ? (uint32_t)uhz : 0u;
    const int32_t chz = lib_bcm2835_vc_get_clock_rate(CLOCK_ID_CORE);
    t->core_hz = chz > 0 ? (uint32_t)chz : 0u;
    netmon_bt_config_read(&c);
    t->bt_controller = c.controller; t->bt_audio = c.audio;
}

static void radio_mark(void);   /* (radio.log, below) */
int netmon_go(void)
{
    struct netmon_table *t = NETMON;
    if (!netmon_alive()) return fail("the monitor is not running");
    if (t->state != NETMON_IDLE) return 1;              /* already going */
    if (!fill_wifi(t)) return 0;
    if (t->order & NETMON_ORDER_BT) fill_bt(t);         /* (it starts again with the WiFi side) */
    radio_mark();
    netmon_client_error[0] = 0;
    t->order = (t->order & NETMON_ORDER_BT) | NETMON_ORDER_WIFI;
    t->order_n++;
#ifdef NETMON_LOCAL
    take();
#endif
    return 1;
}

/* Bluetooth on or off. `now` 0: only noted, for the netmon_go that follows to take with it
 * (one start instead of two). */
int netmon_bt(int on, int now)
{
    struct netmon_table *t = NETMON;
    if (!netmon_alive()) return fail("the monitor is not running");
    if (((t->order & NETMON_ORDER_BT) != 0) == (on != 0)) return 1;
    if (on) { fill_bt(t); radio_mark(); }
    /* With the WiFi side up, it goes all the way down and comes up again with the new
     * order: its driver wants the controller as the card's driver leaves it (found
     * 2026-12-07: started again in place, it stayed at CONNECTING). */
    const int wifi = now && t->state != NETMON_IDLE;
    if (wifi) netmon_stop();
    t->order = on ? t->order | NETMON_ORDER_BT : t->order & ~(uint32_t)NETMON_ORDER_BT;
    if (wifi) return netmon_go();
    if (now) t->order_n++;
#ifdef NETMON_LOCAL
    if (now) take();
#endif
    return 1;
}

void netmon_stop(void)
{
    struct netmon_table *t = NETMON;
    const int radio = t->magic == NETMON_MAGIC && t->state != NETMON_IDLE;
    if (radio) {
        t->order &= ~(uint32_t)NETMON_ORDER_WIFI;       /* (Bluetooth, if on, comes back by itself) */
        const uint32_t n = ++t->order_n;
#ifdef NETMON_LOCAL
        take();
#endif
        for (const uint32_t t0 = uvm2_now_us(); t->done != n && (uint32_t)(uvm2_now_us() - t0) < 1000000u; ) { }
        if (t->done != n) sdio_gpio_out(41, 0);         /* it did not answer: the radio off from here */
    }
    /* (the card's pins are SDHOST's while the radio is on, whether or not THIS program has
     * read the card: the one before it left them so) */
    if (radio || sd_mux_on_sdhost()) {
        sdio_pins_to_card();
        sd_mux_release();
        __real_disk_initialize(0);                      /* (the other controller left the card in a state this one never set) */
    }
}

/* ── THE CARD'S DRIVER, CHOSEN WHEN THE CARD IS FIRST ASKED FOR (the linker's --wrap). A
 * program started while the radio is on finds the first controller taken: its card is on
 * the other one, and the board library's driver must not even initialise (it resets the
 * controller, and the radio's link with it). ── */
DSTATUS __wrap_disk_initialize(BYTE drv)
{
    if (drv == 0 && netmon_alive() && NETMON->state != NETMON_IDLE)
        return sd_mux_card_to_sdhost() ? 0 : STA_NOINIT;
#ifdef NETMON_LOCAL
    /* a program that died with the card on the other controller left its pins there */
    enum { PIN_SD_CLK = 48, FN_ALT0 = 4 };
    if (drv == 0 && sdio_gpio_fsel(PIN_SD_CLK) == FN_ALT0) sdio_pins_to_card();
#endif
    return __real_disk_initialize(drv);
}
DSTATUS __wrap_disk_status(BYTE drv) { return sd_mux_on_sdhost() ? 0 : __real_disk_status(drv); }

int netmon_image_aware(const void *image, uint32_t bytes)
{
    return memmem(image, bytes, netmon_client_mark, sizeof netmon_client_mark) != 0;
}

void netlog(const char *fmt, ...)
{
    struct netmon_table *t = NETMON;
    char line[256];
    va_list ap;
    if (t->magic != NETMON_MAGIC) return;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = (int)sizeof line - 2;
    if (n == 0 || line[n - 1] != '\n') line[n++] = '\n';
    uint32_t w = t->log_w;
    for (int i = 0; i < n; i++) t->log[w++ & (NETMON_LOG_RING - 1u)] = line[i];
    t->log_w = w;
}

int netmon_launch(const char *path);
#ifdef NETMON_LOCAL
/* ── a received image, on the first Zero: written to the card and started by the menu's own
 * way (netmon_launch). Moving it over the running program and jumping (the Zero 2's way,
 * below) never started reliably on this CPU (WiFi Load, 2026-12-18). In a game, the way
 * back to the menu: the sender asks the menu again there. ── */
#define RECEIVED_PATH "piZero1/netload.img"
static void run_received(uint32_t len)
{
    wait_us(300000);                                    /* the monitor's answer to the sender goes out first */
    if (!uvm2_sd_write(RECEIVED_PATH, (const unsigned char *)NETMON_RX_BASE, len)) return;
    netmon_launch(RECEIVED_PATH);
}
#else
/* ── starting a received image: as ../wifi/src/load.c does it, from the monitor's buffer ── */
extern const uint32_t netmon_tramp[], netmon_tramp_end[];
__asm__(".pushsection .text.netmon_tramp,\"ax\",%progbits\n"
        ".arm\n.align 2\n.global netmon_tramp\nnetmon_tramp:\n"
        "    mov  r3, #0x8000\n"
        "1:  ldr  r12, [r0], #4\n"
        "    str  r12, [r3], #4\n"
        "    subs r1, r1, #4\n"
        "    bgt  1b\n"
        "    mov  r12, #0\n"
        "    mcr  p15, 0, r12, c7, c5, 0\n"
        "    mcr  p15, 0, r12, c7, c5, 6\n"
        "    dsb\n"
        "    isb\n"
        "    ldr  r0, [r2]\n"
        "    ldr  r1, [r2, #4]\n"
        "    ldr  r2, [r2, #8]\n"
        "    mov  r3, #0x8000\n"
        "    bx   r3\n"
        ".global netmon_tramp_end\nnetmon_tramp_end:\n"
        ".popsection\n");
extern char __end__[];
void *_sbrk(int);
int  uvm2_pitrex_park_core1(void);

static void run_received(uint32_t len)
{
    const uint32_t bytes = (len + 3u) & ~3u;
    uint32_t *tramp = (uint32_t *)(NETMON_RX_BASE + bytes);
    wait_us(300000);                                    /* the monitor's answer to the sender goes out first */
    if (!uvm2_pitrex_park_core1()) return;
    if (!netmon_image_aware((const void *)NETMON_RX_BASE, len)) netmon_stop();
    /* core 1 must not keep this program's lines (load.c: CORE 1 MUST NOT KEEP THIS PROGRAM'S DATA) */
    if ((uintptr_t)__end__ < LOADER_START) {
        const uintptr_t top = (uintptr_t)_sbrk(0) > (uintptr_t)__end__ ? (uintptr_t)_sbrk(0) : (uintptr_t)__end__;
        for (uintptr_t a = PROGRAM_ADDR; a < top; a += 64) { volatile uint32_t *p = (volatile uint32_t *)a; *p = *p; }
    }
    memcpy(tramp, netmon_tramp, (size_t)((const uint8_t *)netmon_tramp_end - (const uint8_t *)netmon_tramp));
    PITREX_ISB(); PITREX_DSB(); PITREX_DMB();
    PITREX_CLEAN_DATA();
    mmu_disable();
    cache_flush();
    ((void (*)(const void *, uint32_t, const uint32_t *))tramp)((const void *)NETMON_RX_BASE, bytes, (const uint32_t *)R0_STORE);
    for (;;) { }
}
#endif

/* NETMON_REQ_LAUNCH: the menu defines its own (vmm_uvm2.c) and does not come back if the game
 * starts. IN A GAME IT GOES BACK TO THE MENU -- the four buttons' gesture, the SDK's
 * uvm2_pitrex_to_menu -- and the sender asks the menu again there: a test cycle is
 * "wifipush.py --save", then "--launch" twice, with no hand on the power switch. Pushing an
 * image straight over a running game left the PiTrex black more than once (2026-12-11), while
 * a start from the menu has always come up. (The game has no loader of its own: only the menu
 * links uvm2_pitrex_loader.c.) Back here only if there is no menu to go to: 0. */
void uvm2_pitrex_to_menu(void);
__attribute__((weak)) int netmon_launch(const char *path)
{
    (void)path;
    uvm2_pitrex_to_menu();
    return 0;
}

/* where the monitor's log stood when WiFi or Bluetooth was last started: radio.log begins there */
static uint32_t s_radio_from, s_radio_mon_from;
static int s_radio_marked;
static void radio_mark(void)
{
    s_radio_from = NETMON->log_w;
    /* (the monitor's own: published by a monitor that has started a side before; else from 0) */
    s_radio_mon_from = NETMON->mon_ring_magic == NETMON_MON_RING_MAGIC ? *NETMON->mon_ring_w : 0;
    s_radio_marked = 1;
}

#ifndef NETMON_GUEST
/* THE CARD'S radio.log: what the monitor said, written by the menu each time WiFi or Bluetooth
 * comes up or fails -- which chip answered, which files and patch it took, why it stopped. A
 * user's board that does not connect sends this file (a Zero 2 W with the Zero W's chip,
 * 2026-12-21, could only send a photo of a line cut by the screen's edge). Not from a game:
 * a write to the card in the middle of one is the game's time. */
#define RADIO_LOG      "radio.log"
#define RADIO_LOG_MAX  8192u            /* each ring's part: a start and its outcome fit */
static void radio_log(const struct netmon_table *t)
{
    static uint32_t was_wifi = ~0u, was_bt = ~0u;
    static char out[2 * RADIO_LOG_MAX + 256];
    const uint32_t w = t->state, b = t->bt_state;
    const int wifi_now = w != was_wifi && (w == NETMON_UP || w == NETMON_FAILED);
    const int bt_now = b != was_bt && (b == NETMON_BT_ON || b == NETMON_BT_FAILED);
    was_wifi = w; was_bt = b;
    if (!wifi_now && !bt_now) return;
    int o = snprintf(out, 256, "board %s, wifi %s%s%.64s, bluetooth %s%s%.48s\n",
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
                     "Zero 2 W",
#else
                     "Zero W",
#endif
                     w == NETMON_UP ? "up" : w == NETMON_FAILED ? "FAILED" : "-", w == NETMON_FAILED ? ": " : "", w == NETMON_FAILED ? t->error : "",
                     b == NETMON_BT_ON ? "on" : b == NETMON_BT_FAILED ? "FAILED" : "-", b == NETMON_BT_FAILED ? ": " : "", b == NETMON_BT_FAILED ? t->bt_status : "");
    /* FROM THE START that came up or failed, not the ring's end: a network joined again after
     * half an hour of radio left only the radio in the last 8 KB, and not the line that says
     * which chip answered (a user's log, 2026-12-21). The disk's lines say nothing of the radio. */
    /* the monitor's own first: the chip, the patch, why it stopped */
    if (t->mon_ring_magic == NETMON_MON_RING_MAGIC && t->mon_ring && t->mon_ring_size) {
        const uint32_t mend = *t->mon_ring_w, msz = t->mon_ring_size;
        uint32_t m = s_radio_marked && mend - s_radio_mon_from <= msz ? s_radio_mon_from : mend - (mend < msz ? mend : msz);
        if (mend - m > RADIO_LOG_MAX) m = mend - RADIO_LOG_MAX;
        o += snprintf(out + o, 32, "-- the monitor --\n");
        for (; m != mend && (uint32_t)o < RADIO_LOG_MAX + 128u; m++) out[o++] = t->mon_ring[m & (msz - 1u)];
        o += snprintf(out + o, 32, "-- the menu --\n");
    }
    const uint32_t end = t->log_w;
    uint32_t i = s_radio_marked && end - s_radio_from <= NETMON_LOG_RING ? s_radio_from : end - (end < RADIO_LOG_MAX ? end : RADIO_LOG_MAX);
    int line = 1, keep = 1;
    for (; i != end && (uint32_t)o < sizeof out - 1; i++) {
        const char ch = t->log[i & (NETMON_LOG_RING - 1u)];
        if (line) { keep = !(ch == 'd' && i + 5 != end && t->log[(i + 4) & (NETMON_LOG_RING - 1u)] == ':'); line = 0; }
        if (keep) out[o++] = ch;
        if (ch == '\n') line = 1;
    }
    uvm2_sd_write(RADIO_LOG, (const unsigned char *)out, (uint32_t)o);
}
#endif

void netmon_poll(void)
{
    struct netmon_table *t = NETMON;
#ifdef NETMON_LOCAL
    if (netmon_alive()) NETMON_IMAGE->turn();
#endif
    if (t->magic != NETMON_MAGIC || !s_mark[0]) return;
    {   /* A NETWORK THAT WAS LOST IS JOINED AGAIN, from here because the password is read
         * here: the whole way down and up (as netmon_bt does, and for its reason), a few
         * seconds after the loss and then every REJOIN_EVERY_US until it is up. Bluetooth,
         * if on, goes down and comes back with it. */
        static uint32_t seen, due_us, starting_us;
        static int first = 1, rejoin, starting;
        const uint32_t now = uvm2_now_us();
        if (first) { first = 0; seen = t->wifi_lost; }
        if (t->wifi_lost != seen) { seen = t->wifi_lost; rejoin = 1; due_us = now + REJOIN_AFTER_US; }
        /* NOT ONLY A LOST NETWORK: a first join that failed, or that never ends, too */
        if (t->state == NETMON_STARTING) { if (!starting) { starting = 1; starting_us = now; } }
        else starting = 0;
        const int stuck = starting && (uint32_t)(now - starting_us) > JOIN_STUCK_US;
        if (!rejoin && (t->order & NETMON_ORDER_WIFI) && (t->state == NETMON_FAILED || stuck)) {
            rejoin = 1; due_us = now + REJOIN_AFTER_US;
        }
        if (rejoin) {
            if (t->state == NETMON_UP || !(t->order & NETMON_ORDER_WIFI)) rejoin = 0;       /* back, or no longer wanted */
            else if ((t->state == NETMON_FAILED || stuck) && (int32_t)(now - due_us) >= 0) {
                netmon_stop();
                netmon_go();
                starting = 0;
                due_us = uvm2_now_us() + REJOIN_EVERY_US;
            }
        }
    }
    if (t->bt_newkey_n != t->bt_newkey_ack) {           /* a pairing's link key, into config/bt.cfg */
        const uint32_t kn = t->bt_newkey_n;
        struct netmon_bt_config c;
        netmon_bt_config_read(&c);
        struct netmon_bt_choice *who = c.audio.set && !memcmp(c.audio.addr, t->bt_newkey_addr, 6) ? &c.audio
                                     : c.controller.set && !memcmp(c.controller.addr, t->bt_newkey_addr, 6) ? &c.controller : 0;
        if (who) { memcpy(who->key, t->bt_newkey, 16); who->has_key = 1; netmon_bt_config_write(&c); }
        memset(&c, 0, sizeof c);
        t->bt_newkey_ack = kn;
    }
#ifndef NETMON_GUEST
    radio_log(t);
#endif
    if (t->req_n == t->ack_n) return;
    const uint32_t n = t->req_n, kind = t->req_kind, len = t->req_len;
    if (kind == NETMON_REQ_SAVE) {
        static uvm2_sd_file f;
        static uint8_t piece[4096];
        char path[sizeof t->req_path];
        memcpy(path, t->req_path, sizeof path); path[sizeof path - 1] = 0;
        const int ok = uvm2_sd_write(path, (const unsigned char *)NETMON_RX_BASE, len);
        uint32_t c = 0xFFFFFFFFu, k;
        memset(&f, 0, sizeof f);
        if (ok && uvm2_sd_open(path, &f)) {
            while ((k = uvm2_sd_next(&f, piece, sizeof piece)) != 0)
                for (uint32_t i = 0; i < k; i++) { c ^= piece[i]; for (int b = 0; b < 8; b++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u))); }
            uvm2_sd_close(&f);
        }
        t->ack_ok = ok ? 1u : 0u;
        t->ack_crc = ~c;
        t->ack_n = n;
    } else if (kind == NETMON_REQ_RUN) {
        t->ack_ok = 1;
        t->ack_n = n;
        run_received(len);
    } else if (kind == NETMON_REQ_LAUNCH) {
        char path[sizeof t->req_path];
        memcpy(path, t->req_path, sizeof path); path[sizeof path - 1] = 0;
        t->ack_ok = 2;          /* taken, starting; 0 if it comes back */
        t->ack_n = n;           /* taken before it goes: the game that starts finds no request */
        if (!netmon_launch(path)) t->ack_ok = 0;
    } else if (kind == NETMON_REQ_RELOAD) {
        const uint32_t was = t->order;
        t->ack_n = n;                   /* (the table is cleared with the image: the new monitor starts from no request) */
        if (netmon_reload()) {
            if (was & NETMON_ORDER_BT) netmon_bt(1, !(was & NETMON_ORDER_WIFI));
            if (was & NETMON_ORDER_WIFI) netmon_go();
        }
    } else {
        t->ack_n = n;
    }
}

#ifdef NETMON_GUEST
/* A game that knows nothing of this (guest.mk): the SDK's once-a-frame call, ours first. */
void __real_uvm2_pitrex_menu_poll(void);
void __wrap_uvm2_pitrex_menu_poll(void) { netmon_poll(); __real_uvm2_pitrex_menu_poll(); }
#endif
