/* nettest.c — netsvc and sdmux on trial before a game gets them: a counter on the screen,
 * a log line a second, and the card read and written every few seconds with WiFi up. */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "uvm2_draw.h"
#include "uvm2_text.h"
#include "uvm2_sd.h"
#include "sdhost.h"
#include "net.h"
#include "sdmux.h"
#include "netsvc.h"

uint32_t uvm2_now_us(void);

#define LINES 8
#define NETTEST_QUIET_US 15000000u
#define LINE_LEN 31
static char s_line[LINES][LINE_LEN];

static void show(void)
{
    uvm2_draw_intensity(0x70);
    for (int i = 0; i < LINES; i++) if (s_line[i][0]) uvm2_print_text(-115, 100 - i * 20, s_line[i], 3, 0x70);
    uvm2_frame_end();
    uvm2_frame_begin();
}
static void set(int i, const char *f, ...) __attribute__((format(printf, 2, 3)));
static void set(int i, const char *f, ...)
{
    va_list ap;
    va_start(ap, f);
    vsnprintf(s_line[i], LINE_LEN, f, ap);
    va_end(ap);
    for (char *c = s_line[i]; *c; c++) { if (*c >= 'a' && *c <= 'z') *c -= 32; if (*c < 32 || *c > 90) *c = '?'; }
}
static void progress(const char *text) { set(1, "%s", text); show(); }

int main(void)
{
    static unsigned char buf[32768];
    uint32_t frames = 0, reads = 0, read_bad = 0, writes = 0, write_bad = 0, last_read_ms = 0;
    /* NOTHING IS DRAWN until the network has been up for NETTEST_QUIET_US: if the beam's core
     * does not come up, this one is still there to be asked (tools/wifimem.py). */
    set(0, "NETTEST 2");
    const int up = netsvc_start(0);
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < NETTEST_QUIET_US; ) netsvc_poll();
    netlog("nettest: drawing from here");
    for (int i = 0; i < 20; i++) netsvc_poll();
    if (!up) set(2, "%.30s", netsvc.error);
    netlog("nettest: up %d  %s", up, netsvc.stage);
    int may_write = 1;
    {   /* THE CARD TO THE PI'S OTHER CONTROLLER (sdhost.c), and from here no more turns.
         * A file is read through the old way first and again through the new: nothing is
         * written to the card through a driver that does not read it right. */
        uint32_t sum[2] = {0, 0}, len[2] = {0, 0}, n;
        int took = 0;
        for (int pass = 0; pass < 2; pass++) {
            uvm2_sd_file f = {0};
            if (pass == 1) {
                took = sd_mux_card_to_sdhost();
                /* WHICH BLOCK A RUN LOSES: eight blocks of the file table one by one (that
                 * works), then the same eight in one command, and each of the run's blocks
                 * looked for among the eight. */
                static uint8_t one[8 * 512], run[8 * 512];
                uint8_t mbr[512];
                char map[9] = "????????";
                int singles = sdhost_read(0, mbr, 1);
                const uint32_t part = mbr[0x1C6] | mbr[0x1C7] << 8 | mbr[0x1C8] << 16 | (uint32_t)mbr[0x1C9] << 24;
                singles += sdhost_read(part, one, 1);
                const uint32_t fat = part + (one[14] | one[15] << 8);
                for (int k = 0; k < 8; k++) singles += sdhost_read(fat + (uint32_t)k, one + k * 512, 1);
                memset(run, 0xEE, sizeof run);
                const int ran = sdhost_read(fat, run, 8);
                for (int k = 0; k < 8; k++) {
                    map[k] = '-';
                    for (int j = 0; j < 8; j++) if (!memcmp(run + k * 512, one + j * 512, 512)) { map[k] = (char)('0' + j); break; }
                }
                netlog("nettest: singles %d of 10; a run of 8 at block %lu: returned %d, its blocks are the singles' [%s] | %s %08lx",
                       singles, (unsigned long)fat, ran, map, sdhost.failed_at ? sdhost.failed_at : "nothing",
                       (unsigned long)sdhost.failed_status);
                for (int i = 0; i < 10; i++) netsvc_poll();
            }
            if (uvm2_sd_open("wifi/brcmfmac43436-sdio.bin", &f)) {
                while ((n = uvm2_sd_next(&f, buf, sizeof buf)) != 0) { for (uint32_t i = 0; i < n; i++) sum[pass] = sum[pass] * 31u + buf[i]; len[pass] += n; }
                uvm2_sd_close(&f);
            }
        }
        may_write = took && len[0] == 416101u && len[1] == len[0] && sum[1] == sum[0];
        netlog("nettest: the same file, old way %lu bytes %08lx, SDHOST %lu bytes %08lx -> %s", (unsigned long)len[0],
               (unsigned long)sum[0], (unsigned long)len[1], (unsigned long)sum[1], may_write ? "THE SAME: writes allowed" : "NOT THE SAME: no writes");
        netlog("nettest: card on SDHOST %d | core %lu Hz, bus %lu Hz, ocr %08lx | failed: %s %08lx", took,
               (unsigned long)sdhost.core_hz, (unsigned long)sdhost.hz, (unsigned long)sdhost.ocr,
               sdhost.failed_at ? sdhost.failed_at : "nothing", (unsigned long)sdhost.failed_status);
        for (int i = 0; i < 20; i++) netsvc_poll();
    }
    for (;;) {
        frames++;
        netsvc_poll();
        if (frames % 150u == 75u) {                     /* the card, with WiFi up */
            uvm2_sd_file f = {0};
            uint32_t total = 0, n, sum = 0;
            const uint32_t t0 = uvm2_now_us();
            if (uvm2_sd_open("wifi/brcmfmac43436-sdio.bin", &f)) {
                while ((n = uvm2_sd_next(&f, buf, sizeof buf)) != 0) { for (uint32_t i = 0; i < n; i++) sum += buf[i]; total += n; }
                uvm2_sd_close(&f);
            }
            last_read_ms = (uvm2_now_us() - t0) / 1000u;
            reads++;
            if (total != 416101u) read_bad++;
            netlog("nettest: read %lu bytes sum %08lx in %lu ms (turns %lu)", (unsigned long)total, (unsigned long)sum,
                   (unsigned long)last_read_ms, (unsigned long)sd_mux_turns);
        }
        if (may_write && frames % 1500u == 450u) {      /* a megabyte written, read back and compared */
            static unsigned char big[1024 * 1024], back[32768];
            uint32_t x = frames * 2654435761u, bad = 0, total = 0, n;
            for (uint32_t i = 0; i < sizeof big; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; big[i] = (unsigned char)x; }
            const uint32_t t0 = uvm2_now_us();
            const int w = uvm2_sd_write("nettest.big", big, sizeof big);
            const uint32_t t1 = uvm2_now_us();
            uvm2_sd_file f = {0};
            if (uvm2_sd_open("nettest.big", &f)) {
                while ((n = uvm2_sd_next(&f, back, sizeof back)) != 0) {
                    for (uint32_t i = 0; i < n && total + i < sizeof big; i++) if (back[i] != big[total + i]) bad++;
                    total += n;
                }
                uvm2_sd_close(&f);
            }
            netlog("nettest: 1 MB written %d in %lu ms, read back %lu bytes in %lu ms, %lu differ -> %s", w,
                   (unsigned long)((t1 - t0) / 1000u), (unsigned long)total, (unsigned long)((uvm2_now_us() - t1) / 1000u),
                   (unsigned long)bad, w && total == sizeof big && !bad ? "GOOD" : "BAD");
            netlog("nettest: sdhost reads %lu (%lu blocks) writes %lu (%lu blocks) forced %lu unsettled %lu failures %lu: %s %08lx",
                   (unsigned long)sdhost.reads, (unsigned long)sdhost.blocks_read, (unsigned long)sdhost.writes,
                   (unsigned long)sdhost.blocks_written, (unsigned long)sdhost.forced, (unsigned long)sdhost.unsettled,
                   (unsigned long)sdhost.failures, sdhost.failed_at ? sdhost.failed_at : "nothing", (unsigned long)sdhost.failed_status);
        }
        if (may_write && frames % 600u == 300u) {
            char text[48];
            const int n = snprintf(text, sizeof text, "nettest frame %lu\n", (unsigned long)frames);
            writes++;
            if (!uvm2_sd_write("nettest.txt", (const unsigned char *)text, (uint32_t)n)) write_bad++;
            netlog("nettest: write %lu, bad %lu", (unsigned long)writes, (unsigned long)write_bad);
        }
        if (frames % 50u == 0u)
            netlog("nettest: frame %lu poll %lu us (max %lu) rx %lu tx %lu lost %lu", (unsigned long)frames,
                   (unsigned long)netsvc.poll_us_last, (unsigned long)netsvc.poll_us_max, (unsigned long)net.rx_frames,
                   (unsigned long)net.tx_frames, (unsigned long)netsvc.log_lost);
        set(1, "%s", netsvc.stage);
        set(3, "FRAME %lu", (unsigned long)frames);
        set(4, "POLL %lu US MAX %lu", (unsigned long)netsvc.poll_us_last, (unsigned long)netsvc.poll_us_max);
        set(5, "READ %lu BAD %lu %lu MS", (unsigned long)reads, (unsigned long)read_bad, (unsigned long)last_read_ms);
        set(6, "WRITE %lu BAD %lu", (unsigned long)writes, (unsigned long)write_bad);
        set(7, "RX %lu TX %lu", (unsigned long)net.rx_frames, (unsigned long)net.tx_frames);
        show();
    }
}
