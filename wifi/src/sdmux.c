/* sdmux.c — the card's files while WiFi is up.
 *
 * The baremetal SD driver (sd.c) and the WiFi chip both go through the Arasan EMMC
 * controller: the card on GPIO 48-53, the chip on 34-39, one or the other routed to it.
 * (Linux gives the card the Pi's other controller, SDHOST; there is no driver for that
 * here.) Both drivers are polled and neither does anything between two of its own
 * accesses, so they can take turns: each disk access (FatFs's disk_read / disk_write /
 * disk_ioctl, wrapped by the linker: --wrap) moves the controller to the card and back.
 *
 * A turn is: the pins of whoever has it are taken off the controller first — its clock
 * pin held low as a plain output, so the device never sees an edge that is not its own —
 * then the controller gets the other's settings (clock divider, bus width, interrupt
 * masks: what its driver had left), then the other's pins are put on.
 * Each device keeps its own state through the other's turn: an idle card or chip does
 * nothing without a clock.
 *
 * Disk accesses come from the program (process 0) and the WiFi driver's processes only
 * run inside p9_yield, never in the middle of an SDIO command, so a turn never cuts one.
 */
#include <stdint.h>
#include <string.h>
#include "baremetal/ff.h"
#include "baremetal/diskio.h"
#include "sdio.h"
#include "sdmux.h"
#include "sdhost.h"
#include "uvm2_pitrex.h"

uint32_t uvm2_now_us(void);

#define EMMC(off)    (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x300000u + (off)))
enum { CONTROL0 = 0x28, CONTROL1 = 0x2C, INTERRUPT = 0x30, IRPT_MASK = 0x34, IRPT_EN = 0x38, CONTROL2 = 0x3C,
       CLK_EN = 1u << 2, CLK_STABLE = 1u << 1,
       FN_IN = 0, FN_OUT = 1, FN_ALT3 = 7,
       SD_CLK = 48, SD_FIRST = 48, SD_LAST = 53, WIFI_CLK = 34, WIFI_FIRST = 34, WIFI_LAST = 39 };

struct host { uint32_t c0, c1, c2, mask, en; };
static struct host s_sd, s_wifi;
static int s_wifi_up;
uint32_t sd_mux_turns;

static void wait_us(uint32_t us)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < us) { }
}

static void host_save(struct host *h)
{
    h->c0 = EMMC(CONTROL0); h->c1 = EMMC(CONTROL1); h->c2 = EMMC(CONTROL2);
    h->mask = EMMC(IRPT_MASK); h->en = EMMC(IRPT_EN);
}
static void host_apply(const struct host *h)
{
    EMMC(CONTROL1) = h->c1 & ~(uint32_t)CLK_EN;         /* the divider changes with the clock stopped */
    wait_us(20);
    EMMC(CONTROL0) = h->c0;
    EMMC(CONTROL2) = h->c2;
    EMMC(CONTROL1) = h->c1;
    for (int i = 0; i < 1000 && !(EMMC(CONTROL1) & CLK_STABLE); i++) wait_us(10);
    EMMC(IRPT_MASK) = h->mask;
    EMMC(IRPT_EN) = h->en;
    EMMC(INTERRUPT) = 0xFFFFFFFFu;
}
/* a device's pins off the controller: clock low, the rest inputs (pulled up) */
static void pins_off(int clk, int first, int last)
{
    sdio_gpio_out(clk, 0);
    for (int p = first; p <= last; p++) if (p != clk) sdio_gpio_fn(p, FN_IN);
}
static void pins_on(int first, int last)
{
    for (int p = first; p <= last; p++) sdio_gpio_fn(p, FN_ALT3);
    wait_us(50);
}

void sd_mux_capture_sd(void)
{
    host_save(&s_sd);
    for (int p = SD_FIRST + 1; p <= SD_LAST; p++) sdio_gpio_pullup(p);
}
void sd_mux_wifi_up(void) { s_wifi_up = 1; }

/* THE CARD ON ITS OWN CONTROLLER (sdhost.c): no more turns. The WiFi chip's pins stay on
 * the Arasan controller for good and every disk access goes to SDHOST. 1 if the card came
 * up there; if not, its pins go back and the turns go on as before. */
static int s_on_sdhost;
int sd_mux_card_to_sdhost(void)
{
    pins_off(SD_CLK, SD_FIRST, SD_LAST);
    if (sdhost_init()) { s_on_sdhost = 1; return 1; }
    if (!s_wifi_up) for (int p = SD_FIRST; p <= SD_LAST; p++) sdio_gpio_fn(p, FN_ALT3);    /* as they were */
    else pins_off(SD_CLK, SD_FIRST, SD_LAST);
    return 0;
}
/* The network is going away: disk access is the board library's again, on the Arasan
 * controller. The caller has given the card's pins back and initialises the card there. */
void sd_mux_release(void) { s_on_sdhost = 0; s_wifi_up = 0; }
int  sd_mux_on_sdhost(void) { return s_on_sdhost; }

static void to_card(void)
{
    host_save(&s_wifi);
    pins_off(WIFI_CLK, WIFI_FIRST, WIFI_LAST);
    pins_off(SD_CLK, SD_FIRST, SD_LAST);               /* (they were on SDHOST's function) */
    host_apply(&s_sd);
    pins_on(SD_FIRST, SD_LAST);
    sd_mux_turns++;
}
static void to_wifi(void)
{
    host_save(&s_sd);
    pins_off(SD_CLK, SD_FIRST, SD_LAST);
    host_apply(&s_wifi);
    pins_on(WIFI_FIRST, WIFI_LAST);
}

DRESULT __real_disk_read(BYTE pdrv, BYTE *buff, DWORD sector, UINT count);
DRESULT __real_disk_write(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count);
DRESULT __real_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);

/* WHAT READING THE CARD COSTS, said every DISK_SAY_US while there is reading: how many
 * reads, of what sizes, how much, and the time inside them (2026-12-09: CSS's load went to
 * the card, and how was not known). */
void netlog(const char *fmt, ...);
static struct { uint32_t since, reads, sectors, us, one, few, many, one_lo, one_hi, longest; } s_disk;
static void disk_count(UINT count, uint32_t t0, DWORD sector)
{
    enum { DISK_SAY_US = 5000000 };
    const uint32_t now = uvm2_now_us();
    if (!s_disk.since) s_disk.since = t0;
    s_disk.reads++, s_disk.sectors += count, s_disk.us += now - t0;
    if (now - t0 > s_disk.longest) s_disk.longest = now - t0;
    if (count == 1) {      /* where the one-sector reads fall: a FAT or a folder being walked, or data */
        if (!s_disk.one || sector < s_disk.one_lo) s_disk.one_lo = (uint32_t)sector;
        if (!s_disk.one || sector > s_disk.one_hi) s_disk.one_hi = (uint32_t)sector;
        s_disk.one++;
    } else if (count <= 8) s_disk.few++; else s_disk.many++;
    if ((uint32_t)(now - s_disk.since) >= DISK_SAY_US) {
        const uint32_t span = now - s_disk.since, ms = s_disk.us / 1000u;
        netlog("disk: %lu reads (1 sector %lu at %lu..%lu, 2-8 %lu, more %lu), longest %lu us, %lu KB, %lu of %lu ms reading, %lu KB/s while reading",
               (unsigned long)s_disk.reads, (unsigned long)s_disk.one, (unsigned long)s_disk.one_lo, (unsigned long)s_disk.one_hi,
               (unsigned long)s_disk.few, (unsigned long)s_disk.many, (unsigned long)s_disk.longest,
               (unsigned long)(s_disk.sectors / 2u), (unsigned long)ms, (unsigned long)(span / 1000u),
               (unsigned long)(ms ? s_disk.sectors / 2u * 1000u / ms : 0));
        memset(&s_disk, 0, sizeof s_disk);
    }
}

void (*sd_mux_trace)(char op, uint32_t sector, uint32_t count, int way, int done);
#define WAY (s_on_sdhost ? 2 : s_wifi_up ? 1 : 0)
#define TRACE(op, done) do { if (sd_mux_trace) sd_mux_trace(op, (uint32_t)sector, (uint32_t)count, WAY, done); } while (0)
static DRESULT disk_read_way(BYTE pdrv, BYTE *buff, DWORD sector, UINT count);
static DRESULT disk_write_way(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count);
/* WHILE THE SDK KEEPS THE LAST PICTURE UP (uvm2_redraw_keep: the installer, on one core), it is
 * drawn between transfers, and those are no longer than KEEP_SECTORS: 32 KB, less than a picture. */
extern void uvm2_redraw_wait(void) __attribute__((weak));
extern int  uvm2_redraw_keeping(void) __attribute__((weak));
enum { KEEP_SECTORS = 64, SECTOR_BYTES = 512 };
static int keeping(void) { return uvm2_redraw_keeping && uvm2_redraw_wait && uvm2_redraw_keeping(); }
DRESULT __wrap_disk_read(BYTE pdrv, BYTE *buff, DWORD sector, UINT count)
{
    TRACE('r', -1);
    DRESULT r = RES_OK;
    if (keeping()) {
        for (UINT at = 0, n; r == RES_OK && at < count; at += n) {
            n = count - at < KEEP_SECTORS ? count - at : KEEP_SECTORS;
            r = disk_read_way(pdrv, buff + at * SECTOR_BYTES, sector + at, n);
            uvm2_redraw_wait();
        }
    } else r = disk_read_way(pdrv, buff, sector, count);
    TRACE('r', r == RES_OK);
    return r;
}
DRESULT __wrap_disk_write(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count)
{
    TRACE('w', -1);
    DRESULT r = RES_OK;
    if (keeping()) {
        for (UINT at = 0, n; r == RES_OK && at < count; at += n) {
            n = count - at < KEEP_SECTORS ? count - at : KEEP_SECTORS;
            r = disk_write_way(pdrv, buff + at * SECTOR_BYTES, sector + at, n);
            uvm2_redraw_wait();
        }
    } else r = disk_write_way(pdrv, buff, sector, count);
    TRACE('w', r == RES_OK);
    return r;
}
static DRESULT disk_read_way(BYTE pdrv, BYTE *buff, DWORD sector, UINT count)
{
    if (s_on_sdhost) {
        const uint32_t t0 = uvm2_now_us();
        const int ok = sdhost_read(sector, buff, count);
        disk_count(count, t0, sector);
        return ok ? RES_OK : RES_ERROR;
    }
    if (!s_wifi_up) return __real_disk_read(pdrv, buff, sector, count);
    to_card();
    const DRESULT r = __real_disk_read(pdrv, buff, sector, count);
    to_wifi();
    return r;
}
static DRESULT disk_write_way(BYTE pdrv, const BYTE *buff, DWORD sector, UINT count)
{
    if (s_on_sdhost) return sdhost_write(sector, buff, count) ? RES_OK : RES_ERROR;
    if (!s_wifi_up) return __real_disk_write(pdrv, buff, sector, count);
    to_card();
    const DRESULT r = __real_disk_write(pdrv, buff, sector, count);
    to_wifi();
    return r;
}
DRESULT __wrap_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (s_on_sdhost) {
        if (cmd == CTRL_SYNC) return RES_OK;            /* a write here returns with the card ready */
        if (cmd == GET_SECTOR_SIZE) { *(WORD *)buff = 512; return RES_OK; }
        return RES_PARERR;
    }
    if (!s_wifi_up) return __real_disk_ioctl(pdrv, cmd, buff);
    to_card();
    const DRESULT r = __real_disk_ioctl(pdrv, cmd, buff);
    to_wifi();
    return r;
}
