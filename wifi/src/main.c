/* wifi_probe — is the WiFi chip there, and which one is it? (Makefile says why and how.)
 *
 * What the screen shows, a line each:
 *   CFG   config/wifi.cfg as read: the lengths of the ssid and the password, never the text
 *   PINS  the function of GPIO 41 (the chip's power, WL_ON) and 43 (its 32 kHz clock) as the
 *         Pi's firmware left them, and 41's level
 *   CLK   the controller's base clock
 *   OCR   the chip's answer to CMD5 (bit 31: ready; bits 28-30: how many functions)
 *   RCA   its address, and whether it took the select
 *   FN1   function 1 enabled and ready
 *   CHIP  the chip's id register: number, revision, package
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "sdio.h"

uint32_t uvm2_now_us(void);

#define LINES    10
#define LINE_LEN 30
#define LEFT     (-115)
#define TOP_Y    100
#define STEP     20
#define SCALE    3
#define BRIGHT   0x70

#define WL_ON_PIN   41
#define WL_CLK_PIN  43
#define FN0 0
#define FN1 1
#define CCCR_IO_ENABLE 0x02u
#define CCCR_IO_READY  0x03u
#define SB_ADDR        0x1000Au         /* function 1: the backplane window's address, 3 bytes */
#define SB_32BIT       0x8000u
#define ENUM_BASE      0x18000000u      /* the chip's first core: its id register is at 0 */
#define OCR_3V3        (3u << 20)
#define OCR_READY      (1u << 31)
#define CFG_PATH       "config/wifi.cfg"
#define CFG_MAX        512

static char s_line[LINES][LINE_LEN];
static int  s_lines;

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void say(const char *fmt, ...)
{
    va_list ap;
    if (s_lines >= LINES) return;
    va_start(ap, fmt);
    vsnprintf(s_line[s_lines++], LINE_LEN, fmt, ap);
    va_end(ap);
}

static void wait_ms(uint32_t ms)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < ms * 1000u) { }
}

/* the value of `key=` in the file's text: its length, -1 if the key is not there */
static int cfg_len(const char *text, const char *key)
{
    const size_t kl = strlen(key);
    for (const char *p = text; *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            int n = 0;
            for (p += kl + 1; *p && *p != '\n' && *p != '\r'; p++) n++;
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
    uvm2_sd_file f = {0};
    if (!uvm2_sd_open(CFG_PATH, &f)) { say("CFG NOT FOUND"); return; }
    const uint32_t n = uvm2_sd_next(&f, (unsigned char *)text, CFG_MAX);
    uvm2_sd_close(&f);
    text[n] = 0;
    say("CFG SSID %d PASS %d", cfg_len(text, "ssid"), cfg_len(text, "password"));
}

static int chip_up(void)
{
    uint32_t r = 0, ocr = 0;
    sdio_cmd(0, 0, &r);
    sdio_cmd(5, 0, &ocr);
    for (int i = 0; i < 6 && !(ocr & OCR_READY); i++) {
        if (!sdio_cmd(5, OCR_3V3, &ocr)) ocr &= ~OCR_READY;      /* (a failure leaves the interrupt bits) */
        wait_ms(100);
    }
    say("OCR %08lX", (unsigned long)ocr);
    return (ocr & OCR_READY) != 0;
}

static void probe(void)
{
    say("PINS 41 F%lu L%d 43 F%lu", (unsigned long)sdio_gpio_fsel(WL_ON_PIN), sdio_gpio_level(WL_ON_PIN),
        (unsigned long)sdio_gpio_fsel(WL_CLK_PIN));
    say("CLK %lu", (unsigned long)sdio_host_init());
    if (!chip_up()) {
        /* no answer: perhaps nobody switched the chip on. Do it and ask once more. */
        sdio_gpio_out(WL_ON_PIN, 0); wait_ms(50);
        sdio_gpio_out(WL_ON_PIN, 1); wait_ms(250);
        say("WL ON DRIVEN");
        if (!chip_up()) return;
    }
    uint32_t r = 0;
    if (!sdio_cmd(3, 0, &r)) { say("RCA FAIL %08lX", (unsigned long)r); return; }
    const uint32_t rca = r >> 16;
    const int sel = sdio_cmd(7, rca << 16, &r);
    say("RCA %04lX SEL %d", (unsigned long)rca, sel);
    if (!sel) return;

    sdio_wr(FN0, CCCR_IO_ENABLE, 1 << FN1);
    int ready = 0;
    for (int i = 0; i < 10 && !ready; i++) {
        const int v = sdio_rd(FN0, CCCR_IO_READY);
        ready = v >= 0 && (v & (1 << FN1));
        if (!ready) wait_ms(100);
    }
    say("FN1 READY %d", ready);
    if (!ready) return;

    const int a = sdio_wr(FN1, SB_ADDR,     (int)((ENUM_BASE >> 8) & 0x80u));
    const int b = sdio_wr(FN1, SB_ADDR + 1, (int)((ENUM_BASE >> 16) & 0xFFu));
    const int c = sdio_wr(FN1, SB_ADDR + 2, (int)((ENUM_BASE >> 24) & 0xFFu));
    if (!(a && b && c)) { say("WINDOW FAIL %d%d%d", a, b, c); return; }
    uint8_t id[4] = {0};
    if (!sdio_rd_ext(FN1, SB_32BIT, id, 4)) {
        /* the same register a byte at a time, in case the extended read is what failed */
        int v[4];
        for (int i = 0; i < 4; i++) v[i] = sdio_rd(FN1, SB_32BIT + (uint32_t)i);
        say("EXT FAIL B %02X %02X %02X %02X", v[0] & 0xFF, v[1] & 0xFF, v[2] & 0xFF, v[3] & 0xFF);
        return;
    }
    const uint32_t w = (uint32_t)id[0] | ((uint32_t)id[1] << 8) | ((uint32_t)id[2] << 16) | ((uint32_t)id[3] << 24);
    say("CHIP %lu %04lX", (unsigned long)(w & 0xFFFFu), (unsigned long)(w & 0xFFFFu));
    say("REV %lu PKG %lu RAW %08lX", (unsigned long)((w >> 16) & 0xFu), (unsigned long)((w >> 20) & 0xFu), (unsigned long)w);
}

int main(void)
{
    say("WIFI PROBE 1");     /* (the runtime has the first frame open already) */
    read_cfg();                 /* the card first: the probe takes its controller away */
    probe();
    sdio_card_back();           /* the menu reads the card again on the way back */
    say("END");
    for (;;) {
        uvm2_draw_intensity(BRIGHT);
        for (int i = 0; i < s_lines; i++) uvm2_print_text(LEFT, TOP_Y - i * STEP, s_line[i], SCALE, BRIGHT);
        uvm2_frame_end();
        uvm2_frame_begin();
    }
}
