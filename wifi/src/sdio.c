/* sdio.c — see sdio.h. Everything is polled: no interrupt, no DMA. */
#include "sdio.h"
#include "uvm2_pitrex.h"

uint32_t uvm2_now_us(void);
int32_t  lib_bcm2835_vc_get_clock_rate(uint32_t id);       /* the baremetal library */
#define VC_CLOCK_ID_EMMC 1u

#define PERI          UVM2_PITREX_PERI_BASE
#define GPIO(off)     (*(volatile uint32_t *)(PERI + 0x200000u + (off)))
#define GPFSEL(n)     GPIO(4u * (n))
#define GPSET(n)      GPIO(0x1Cu + 4u * (n))
#define GPCLR(n)      GPIO(0x28u + 4u * (n))
#define GPLEV(n)      GPIO(0x34u + 4u * (n))
#define GPPUD         GPIO(0x94u)
#define GPPUDCLK(n)   GPIO(0x98u + 4u * (n))
#define EMMC(off)     (*(volatile uint32_t *)(PERI + 0x300000u + (off)))

enum {  /* the controller's registers */
    BLKSIZECNT = 0x04, ARG1 = 0x08, CMDTM = 0x0C, RESP0 = 0x10, DATA = 0x20, STATUS = 0x24,
    CONTROL0 = 0x28, CONTROL1 = 0x2C, INTERRUPT = 0x30, IRPT_MASK = 0x34, IRPT_EN = 0x38,
    /* CONTROL1 */
    SRST_DATA = 1u << 26, SRST_CMD = 1u << 25, SRST_HC = 1u << 24, DATA_TO_SHIFT = 16,
    CLK_EN = 1u << 2, CLK_STABLE = 1u << 1, CLK_INTLEN = 1u << 0,
    /* CMDTM */
    IS_DATA = 1u << 21, IX_CHK = 1u << 20, CRC_CHK = 1u << 19, RESP_48 = 2u << 16,
    RESP_48_BUSY = 3u << 16, CARD_TO_HOST = 1u << 4,
    /* INTERRUPT */
    INT_ERR = 1u << 15, INT_READ_RDY = 1u << 5, INT_DATA_DONE = 1u << 1, INT_CMD_DONE = 1u << 0,
    /* STATUS */
    CMD_INHIBIT = 1u << 0,
};
#define INIT_HZ        400000u
#define DATA_TIMEOUT   14u              /* the data timeout's exponent (Plan 9's value) */
#define REG_GAP_US     20u              /* between register writes at the slow clock */
#define CMD_TIMEOUT_US 200000u
#define ALT0 4u
#define ALT3 7u
#define FSEL_IN  0u
#define FSEL_OUT 1u
#define PULL_OFF 0u
#define PULL_UP  2u

static void wait_us(uint32_t us)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < us) { }
}
static void wr(uint32_t reg, uint32_t v) { wait_us(REG_GAP_US); EMMC(reg) = v; }

static void gpio_fsel(int pin, uint32_t fn)
{
    const uint32_t shift = (uint32_t)(pin % 10) * 3u;
    GPFSEL(pin / 10) = (GPFSEL(pin / 10) & ~(7u << shift)) | (fn << shift);
}
static void gpio_pull(int pin, uint32_t mode)
{
    GPPUD = mode;
    wait_us(150);
    GPPUDCLK(pin / 32) = 1u << (pin % 32);
    wait_us(150);
    GPPUD = 0;
    GPPUDCLK(pin / 32) = 0;
}
uint32_t sdio_gpio_fsel(int pin) { return (GPFSEL(pin / 10) >> ((pin % 10) * 3)) & 7u; }
int      sdio_gpio_level(int pin) { return (int)((GPLEV(pin / 32) >> (pin % 32)) & 1u); }
void     sdio_gpio_out(int pin, int level)
{
    if (level) GPSET(pin / 32) = 1u << (pin % 32); else GPCLR(pin / 32) = 1u << (pin % 32);
    gpio_fsel(pin, FSEL_OUT);
}

static void bus_clock(uint32_t base, uint32_t hz)
{
    uint32_t div = base / (hz << 1);
    if (base / (div << 1) > hz) div++;
    wr(CONTROL1, ((div & 0xFFu) << 8) | (((div >> 8) & 3u) << 6) | (DATA_TIMEOUT << DATA_TO_SHIFT) | CLK_EN | CLK_INTLEN);
    for (int i = 0; i < 1000 && !(EMMC(CONTROL1) & CLK_STABLE); i++) wait_us(1000);
}

void sdio_gpio_fn(int pin, uint32_t fn) { gpio_fsel(pin, fn); }
void sdio_gpio_pullup(int pin) { gpio_pull(pin, PULL_UP); }

enum { CONTROL2 = 0x3C };
static struct { uint32_t c0, c1, c2, mask, en; int kept; } s_card;

/* The reverse of sdio_host_init's pin moves: the chip's pins left alone, the card's back on
 * this controller, for the next program's own card driver to start from. */
void sdio_pins_to_card(void)
{
    for (int pin = 34; pin <= 39; pin++) gpio_fsel(pin, FSEL_IN);
    for (int pin = 48; pin <= 53; pin++) gpio_fsel(pin, ALT3);
}

/* The card's settings as its driver left them, once (a second call keeps the first). Called by
 * sdio_host_init; a program whose WiFi driver sets the controller up by itself (p9emmc.c) calls
 * it before that driver starts. */
void sdio_card_keep(void)
{
    if (s_card.kept) return;
    s_card.c0 = EMMC(CONTROL0); s_card.c1 = EMMC(CONTROL1); s_card.c2 = EMMC(CONTROL2);
    s_card.mask = EMMC(IRPT_MASK); s_card.en = EMMC(IRPT_EN);
    s_card.kept = 1;
}

/* The card back as its driver left it: the chip's pins off, the controller's settings from
 * before sdio_host_init (the divider changed with the clock stopped), the card's pins on. */
void sdio_card_back(void)
{
    if (!s_card.kept) return;
    for (int pin = 34; pin <= 39; pin++) gpio_fsel(pin, FSEL_IN);
    wr(CONTROL1, s_card.c1 & ~(uint32_t)CLK_EN);
    wr(CONTROL0, s_card.c0);
    wr(CONTROL2, s_card.c2);
    wr(CONTROL1, s_card.c1);
    for (int i = 0; i < 1000 && !(EMMC(CONTROL1) & CLK_STABLE); i++) wait_us(10);
    wr(IRPT_MASK, s_card.mask);
    wr(IRPT_EN, s_card.en);
    wr(INTERRUPT, ~0u);
    for (int pin = 48; pin <= 53; pin++) gpio_fsel(pin, ALT3);
    s_card.kept = 0;
}

/* THE CARD'S CONTROLLER SETTINGS, kept across a program's use of it for the chip.
 * sdio_host_init resets the controller, so the clock divider, bus width and interrupt masks
 * the card's driver left are gone; a program that gives the card back must put them back too,
 * or the next read of the card (the menu's vmmenu.ini, on the way back: "ERROR! 1",
 * Zero 1 2026-12-18) goes nowhere. */

uint32_t sdio_host_init(void)
{
    sdio_card_keep();
    int32_t base = lib_bcm2835_vc_get_clock_rate(VC_CLOCK_ID_EMMC);
    if (base <= 0) base = 100000000;
    for (int pin = 48; pin <= 53; pin++) gpio_fsel(pin, ALT0);      /* the card's pins: off this controller */
    for (int pin = 34; pin <= 39; pin++) {                          /* the WiFi chip's: onto it */
        gpio_fsel(pin, ALT3);
        gpio_pull(pin, pin == 34 ? PULL_OFF : PULL_UP);
    }
    wr(CONTROL1, SRST_HC);
    wait_us(10000);
    for (int i = 0; i < 1000 && (EMMC(CONTROL1) & SRST_HC); i++) wait_us(1000);
    wr(CONTROL1, SRST_DATA);
    wait_us(10000);
    wr(CONTROL1, 0);
    wr(CONTROL0, 0);                    /* one data line, not high speed */
    bus_clock((uint32_t)base, INIT_HZ);
    wr(IRPT_EN, 0);
    wr(IRPT_MASK, ~0u);
    wr(INTERRUPT, ~0u);
    return (uint32_t)base;
}

static int command(uint32_t c, uint32_t arg, uint32_t *resp)
{
    if (EMMC(STATUS) & CMD_INHIBIT) {
        wr(CONTROL1, EMMC(CONTROL1) | SRST_CMD);
        for (int i = 0; i < 1000 && (EMMC(CONTROL1) & SRST_CMD); i++) wait_us(100);
    }
    wr(ARG1, arg);
    wr(INTERRUPT, EMMC(INTERRUPT));
    wr(CMDTM, c);
    const uint32_t t0 = uvm2_now_us();
    uint32_t i;
    while (((i = EMMC(INTERRUPT)) & (INT_CMD_DONE | INT_ERR)) == 0)
        if ((uint32_t)(uvm2_now_us() - t0) > CMD_TIMEOUT_US) break;
    if ((i & (INT_CMD_DONE | INT_ERR)) != INT_CMD_DONE) {
        wr(INTERRUPT, i);
        if (EMMC(STATUS) & CMD_INHIBIT) {
            wr(CONTROL1, EMMC(CONTROL1) | SRST_CMD);
            for (int k = 0; k < 1000 && (EMMC(CONTROL1) & SRST_CMD); k++) wait_us(100);
        }
        *resp = i;
        return 0;
    }
    wr(INTERRUPT, i & ~(INT_DATA_DONE | INT_READ_RDY));
    *resp = EMMC(RESP0);
    return 1;
}

int sdio_cmd(uint32_t index, uint32_t arg, uint32_t *resp)
{
    uint32_t flags;
    switch (index) {
    case 0:  flags = IX_CHK; break;                         /* no response */
    case 5:  flags = RESP_48; break;
    case 7:  flags = RESP_48_BUSY | IX_CHK | CRC_CHK; break;
    default: flags = RESP_48 | IX_CHK | CRC_CHK; break;     /* 3, 52 */
    }
    return command((index << 24) | flags, arg, resp);
}

int sdio_rd(int fn, uint32_t addr)
{
    uint32_t r;
    if (!sdio_cmd(52, ((uint32_t)(fn & 7) << 28) | ((addr & 0x1FFFFu) << 9), &r)) return -1;
    if (r & 0xCF00u) return -1;
    return (int)(r & 0xFFu);
}
int sdio_wr(int fn, uint32_t addr, int data)
{
    uint32_t r;
    for (int retry = 0; retry < 10; retry++)
        if (sdio_cmd(52, (1u << 31) | ((uint32_t)(fn & 7) << 28) | ((addr & 0x1FFFFu) << 9) | ((uint32_t)data & 0xFFu), &r)
            && !(r & 0xCF00u)) return 1;
    return 0;
}

int sdio_rd_ext(int fn, uint32_t addr, uint8_t *dst, uint32_t len)
{
    uint32_t r;
    wr(BLKSIZECNT, (1u << 16) | len);
    if (!command((53u << 24) | RESP_48 | IX_CHK | CRC_CHK | IS_DATA | CARD_TO_HOST,
                 ((uint32_t)(fn & 7) << 28) | (1u << 26) | ((addr & 0x1FFFFu) << 9) | (len & 0x1FFu), &r)) return 0;
    const uint32_t t0 = uvm2_now_us();
    uint32_t i;
    while (((i = EMMC(INTERRUPT)) & (INT_READ_RDY | INT_ERR)) == 0)
        if ((uint32_t)(uvm2_now_us() - t0) > CMD_TIMEOUT_US) return 0;
    if (i & INT_ERR) { wr(INTERRUPT, i); return 0; }
    for (uint32_t k = 0; k < len; k += 4) {
        const uint32_t w = EMMC(DATA);
        dst[k] = (uint8_t)w; dst[k + 1] = (uint8_t)(w >> 8); dst[k + 2] = (uint8_t)(w >> 16); dst[k + 3] = (uint8_t)(w >> 24);
    }
    while (((i = EMMC(INTERRUPT)) & (INT_DATA_DONE | INT_ERR)) == 0)
        if ((uint32_t)(uvm2_now_us() - t0) > CMD_TIMEOUT_US) break;
    wr(INTERRUPT, i);
    return (i & INT_ERR) ? 0 : 1;
}
