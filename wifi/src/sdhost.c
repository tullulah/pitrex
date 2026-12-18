/* sdhost.c — the SD card on the Pi's OTHER controller (SDHOST), polled.
 *
 * The board library reads the card through the Arasan controller (EMMC), which is also the
 * only one the WiFi chip's pins (GPIO 34-39) can be given to; sdmux.c has the two take
 * turns on it. The card's pins (GPIO 48-53) can be given to SDHOST instead (function ALT0),
 * which is what Linux does on this board: then the card and the radio never meet, a program
 * that knows nothing of the network cannot disturb it, and nothing has to be locked between
 * cores.
 *
 * Register use, the order of bring-up and the two oddities marked below follow Linux's
 * drivers/mmc/host/bcm2835.c (Phil Elwell, Lubomir Rintel, Eric Anholt); nothing of theirs
 * is compiled here. The card is initialised from nothing: whatever the other controller
 * had negotiated with it is dropped by CMD0.
 */
#include <stdint.h>
#include <string.h>
#include "sdhost.h"
#include "sdio.h"
#include "uvm2_pitrex.h"

uint32_t uvm2_now_us(void);
int32_t  lib_bcm2835_vc_get_clock_rate(uint32_t clock_id);      /* the board library (pi_support.c) */

#define HOST(off) (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x202000u + (off)))   /* the board's peripherals: 0x3F... on a Zero 2, 0x20... on the first Zero */
enum { SDCMD = 0x00, SDARG = 0x04, SDTOUT = 0x08, SDCDIV = 0x0C, SDRSP0 = 0x10, SDHSTS = 0x20, SDVDD = 0x30,
       SDEDM = 0x34, SDHCFG = 0x38, SDHBCT = 0x3C, SDDATA = 0x40, SDHBLC = 0x50 };
enum { CMD_NEW = 0x8000, CMD_FAIL = 0x4000, CMD_BUSY = 0x800, CMD_NO_RESP = 0x400, CMD_LONG = 0x200,
       CMD_WRITE = 0x80, CMD_READ = 0x40,
       NO_CRC = 1u << 16 };             /* ours, not the controller's: the answer carries no CRC (R3) */
enum { HSTS_FIFO = 0x08, HSTS_CRC7 = 0x10, HSTS_CRC16 = 0x20, HSTS_CMD_TIMEOUT = 0x40, HSTS_REW_TIMEOUT = 0x80,
       HSTS_ERRORS = HSTS_FIFO | HSTS_CRC7 | HSTS_CRC16 | HSTS_CMD_TIMEOUT | HSTS_REW_TIMEOUT,
       HSTS_CLEAR = 0x7F8 };
enum { HCFG_WIDE_INT = 0x02, HCFG_WIDE_EXT = 0x04, HCFG_SLOW_CARD = 0x08 };
enum { EDM_FSM = 0x0F, EDM_FORCE_DATA = 1u << 19,
       FSM_IDENT = 0, FSM_DATA = 1, FSM_READDATA = 2, FSM_WRITEDATA = 3, FSM_READWAIT = 4, FSM_READCRC = 5,
       FSM_WRITESTART1 = 10, FSM_WRITESTART2 = 11,
       FIFO_WORDS = 16 };
#define EDM_FILL(edm) (((edm) >> 4) & 0x1Fu)
enum { CLOCK_ID_CORE = 4, FN_ALT0 = 4, CARD_CLK = 48, CARD_LAST = 53,
       HZ_IDENT = 400000, HZ_DATA = 25000000, BLOCK = 512 };

struct sdhost_state sdhost;
/* CMD23 (the block count said beforehand, so the card stops by itself and no CMD12 is owed):
 * 1 until the card refuses it once */
static int s_counted = 1;
static int cmd(uint32_t index, uint32_t arg, uint32_t flags, uint32_t *resp);
static int counted(uint32_t n)
{
    uint32_t r;
    if (n < 2u || !s_counted) return 0;
    if (cmd(23, n, 0, &r)) return 1;
    s_counted = 0; sdhost.failures--;           /* not a failure: an older card */
    return 0;
}
static uint32_t s_rca, s_core_hz;
static int s_block_addressed;

static void wait_us(uint32_t us)
{
    const uint32_t t0 = uvm2_now_us();
    while ((uint32_t)(uvm2_now_us() - t0) < us) { }
}

/* the bus clock: core / (divider + 2), never above `hz` */
static void set_clock(uint32_t hz)
{
    uint32_t div = s_core_hz / hz;
    if (div < 2u) div = 2u;
    if (s_core_hz / div > hz) div++;
    div -= 2u;
    if (div > 0x7FFu) div = 0x7FFu;
    HOST(SDCDIV) = div;
    sdhost.hz = s_core_hz / (div + 2u);
    HOST(SDTOUT) = sdhost.hz / 2u;              /* half a second of the card's silence is a time-out */
}

static int fail(const char *where, uint32_t status)
{
    sdhost.failed_at = where;
    sdhost.failed_status = status;
    sdhost.failures++;
    return 0;
}

/* One command. flags: the SDCMD bits it needs, and NO_CRC. 1 if it went; resp gets 1 word,
 * or 4 with CMD_LONG. */
static int cmd(uint32_t index, uint32_t arg, uint32_t flags, uint32_t *resp)
{
    uint32_t t0 = uvm2_now_us();
    while (HOST(SDCMD) & CMD_NEW)
        if ((uint32_t)(uvm2_now_us() - t0) > 100000u) return fail("the previous command never ended", HOST(SDHSTS));
    const uint32_t before = HOST(SDHSTS);
    if (before & HSTS_ERRORS) HOST(SDHSTS) = before & HSTS_CLEAR;
    HOST(SDARG) = arg;
    HOST(SDCMD) = (index & 0x3Fu) | (flags & 0xFFFFu) | CMD_NEW;
    t0 = uvm2_now_us();
    while (HOST(SDCMD) & CMD_NEW)
        if ((uint32_t)(uvm2_now_us() - t0) > 2000000u) return fail("a command never ended", index);
    if (HOST(SDCMD) & CMD_FAIL) {
        const uint32_t st = HOST(SDHSTS);
        HOST(SDHSTS) = st & HSTS_CLEAR;
        if (!((st & HSTS_CRC7) && !(st & HSTS_CMD_TIMEOUT) && (flags & NO_CRC)))
            return fail("a command failed", index << 16 | (st & 0xFFFFu));
    }
    if (resp) {
        resp[0] = HOST(SDRSP0);
        if (flags & CMD_LONG) for (int i = 1; i < 4; i++) resp[i] = HOST(SDRSP0 + 4u * (uint32_t)i);
    }
    return 1;
}

static int acmd(uint32_t index, uint32_t arg, uint32_t flags, uint32_t *resp)
{
    uint32_t r;
    return cmd(55, s_rca << 16, 0, &r) && cmd(index, arg, flags, resp);
}

/* THE STATE MACHINE AFTER A TRANSFER (Linux: bcm2835_wait_transfer_complete). It should go
 * back to its idle states by itself; after a read it can stay in "read wait" and after a
 * write in "write start 1", and from there only forcing data mode frees it. */
static void settle(int was_read)
{
    const uint32_t stuck = was_read ? FSM_READWAIT : FSM_WRITESTART1;
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < 100000u; ) {
        const uint32_t edm = HOST(SDEDM), fsm = edm & EDM_FSM;
        if (fsm == FSM_IDENT || fsm == FSM_DATA) return;
        if (fsm == stuck) { HOST(SDEDM) = edm | EDM_FORCE_DATA; sdhost.forced++; return; }
    }
    sdhost.unsettled++;
}

static int data_error(const char *where)
{
    const uint32_t st = HOST(SDHSTS);
    if (!(st & (HSTS_CRC16 | HSTS_REW_TIMEOUT | HSTS_FIFO))) return 0;
    HOST(SDHSTS) = st & HSTS_CLEAR;
    fail(where, st);
    return 1;
}

extern void uvm2_redraw_wait(void) __attribute__((weak));
/* the card back in "transfer" and ready for data, after a write */
static int card_ready(void)
{
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < 2000000u; ) {
        uint32_t r;
        if (!cmd(13, s_rca << 16, 0, &r)) return 0;
        if ((r & 0x100u) && ((r >> 9) & 0xFu) == 4u) return 1;
        if (uvm2_redraw_wait) uvm2_redraw_wait();      /* the card is writing: the picture goes on */
    }
    return fail("the card stayed busy after a write", 0);
}

int sdhost_read(uint32_t lba, uint8_t *buf, uint32_t n)
{
    if (!sdhost.ready || !n) return 0;
    uint32_t words = n * (BLOCK / 4u), r, t_last = uvm2_now_us();
    int ok = 1;
    const int pre = counted(n);
    HOST(SDHBCT) = BLOCK;
    HOST(SDHBLC) = n;
    if (!cmd(n > 1u ? 18u : 17u, s_block_addressed ? lba : lba * BLOCK, CMD_READ, &r)) return 0;
    while (words) {
        const uint32_t edm = HOST(SDEDM);
        uint32_t have = EDM_FILL(edm);
        if (have) {
            if (have > words) have = words;
            for (; have; have--, words--, buf += 4) { const uint32_t w = HOST(SDDATA); memcpy(buf, &w, 4); }
            t_last = uvm2_now_us();
            continue;
        }
        const uint32_t fsm = edm & EDM_FSM;
        /* (the status is looked at once the data is all in: mid-transfer it shows errors
         *  that the finished transfer does not have) */
        /* (the state machine passes through other states between blocks: only time, or the
         *  controller's own time-out, says a read has stopped -- as Linux's driver does) */
        if ((HOST(SDHSTS) & HSTS_REW_TIMEOUT) || (uint32_t)(uvm2_now_us() - t_last) > 500000u) {
            ok = fail("a read stopped short", words << 8 | fsm);
            HOST(SDHSTS) = HSTS_CLEAR;
            break;
        }
    }
    /* HOW A TRANSFER ENDS (Linux: bcm2835_transfer_complete): an open-ended run, or a broken
     * one, is closed with CMD12; any other -- one block, or a run whose count was announced
     * -- has no command after it, and it is the state machine that must be seen back at
     * rest (settle). I had the two the other way round, and every second read got no data. */
    if ((n > 1u && !pre) || !ok) { if (!cmd(12, 0, CMD_BUSY, &r)) ok = 0; }
    else settle(1);
    if (ok && data_error("a read's end")) { ok = 0; sdhost.end_errors++; }
    if (ok) { sdhost.reads++; sdhost.blocks_read += n; }
    return ok;
}

int sdhost_write(uint32_t lba, const uint8_t *buf, uint32_t n)
{
    if (!sdhost.ready || !n) return 0;
    uint32_t words = n * (BLOCK / 4u), r, t_last = uvm2_now_us();
    int ok = 1;
    const int pre = counted(n);
    HOST(SDHBCT) = BLOCK;
    HOST(SDHBLC) = n;
    if (!cmd(n > 1u ? 25u : 24u, s_block_addressed ? lba : lba * BLOCK, CMD_WRITE, &r)) return 0;
    while (words) {
        const uint32_t edm = HOST(SDEDM);
        uint32_t room = FIFO_WORDS - EDM_FILL(edm);
        if (room > FIFO_WORDS) room = 0;
        if (room) {
            if (room > words) room = words;
            for (; room; room--, words--, buf += 4) { uint32_t w; memcpy(&w, buf, 4); HOST(SDDATA) = w; }
            t_last = uvm2_now_us();
            continue;
        }
        const uint32_t fsm = edm & EDM_FSM;
        if (data_error("a write's data")) { ok = 0; break; }
        /* (between blocks it passes through "write crc" and the two "write wait" states:
         *  as in a read, only time or the controller's time-out says it has stopped) */
        if ((HOST(SDHSTS) & HSTS_REW_TIMEOUT) || (uint32_t)(uvm2_now_us() - t_last) > 1000000u) {
            ok = fail("a write stopped short", words << 8 | fsm);
            HOST(SDHSTS) = HSTS_CLEAR;
            break;
        }
    }
    if ((n > 1u && !pre) || !ok) { if (!cmd(12, 0, CMD_BUSY, &r)) ok = 0; }
    else settle(0);
    if (ok && data_error("a write's end")) ok = 0;
    if (!card_ready()) ok = 0;
    if (ok) { sdhost.writes++; sdhost.blocks_written += n; }
    return ok;
}

int sdhost_init(void)
{
    uint32_t r[4];
    memset(&sdhost, 0, sizeof sdhost);
    s_rca = 0;
    s_core_hz = (uint32_t)lib_bcm2835_vc_get_clock_rate(CLOCK_ID_CORE);
    sdhost.core_hz = s_core_hz;
    if (s_core_hz < 1000000u) return fail("the firmware gave no core clock", s_core_hz);

    /* the controller from nothing, as Linux's bcm2835_reset_internal */
    HOST(SDVDD) = 0;
    HOST(SDCMD) = 0;
    HOST(SDARG) = 0;
    HOST(SDTOUT) = 0xF00000u;
    HOST(SDCDIV) = 0;
    HOST(SDHSTS) = HSTS_CLEAR;
    HOST(SDHCFG) = 0;
    HOST(SDHBCT) = 0;
    HOST(SDHBLC) = 0;
    {   /* the FIFO's thresholds: 4 words, read and write */
        uint32_t edm = HOST(SDEDM);
        edm &= ~((0x1Fu << 14) | (0x1Fu << 9));
        edm |= (4u << 14) | (4u << 9);
        HOST(SDEDM) = edm;
    }
    wait_us(20000);
    HOST(SDVDD) = 1;
    wait_us(20000);
    /* "slow card": no clever clock switching, which a fast core clock breaks (Linux says) */
    HOST(SDHCFG) = HCFG_SLOW_CARD | HCFG_WIDE_INT;
    set_clock(HZ_IDENT);

    /* the card's pins: off the other controller, on this one */
    for (int p = CARD_CLK; p <= CARD_LAST; p++) sdio_gpio_fn(p, FN_ALT0);
    for (int p = CARD_CLK + 1; p <= CARD_LAST; p++) sdio_gpio_pullup(p);
    wait_us(5000);                              /* (and more than the 74 clocks a card wants first) */

    if (!cmd(0, 0, CMD_NO_RESP, 0)) return 0;
    wait_us(2000);
    if (!cmd(8, 0x1AAu, 0, r) || (r[0] & 0xFFFu) != 0x1AAu) return fail("no answer to CMD8 (an old card?)", r[0]);
    const uint32_t t0 = uvm2_now_us();
    do {
        if (!acmd(41, 0x40FF8000u, NO_CRC, r)) return 0;
        if ((uint32_t)(uvm2_now_us() - t0) > 2000000u) return fail("the card never left power-up", r[0]);
    } while (!(r[0] & 0x80000000u));
    s_block_addressed = (r[0] >> 30) & 1u;
    sdhost.ocr = r[0];
    if (!cmd(2, 0, CMD_LONG, r)) return 0;
    if (!cmd(3, 0, 0, r)) return 0;
    s_rca = r[0] >> 16;
    if (!cmd(7, s_rca << 16, CMD_BUSY, r)) return 0;
    if (!acmd(6, 2, 0, r)) return 0;            /* four data lines */
    HOST(SDHCFG) = HOST(SDHCFG) | HCFG_WIDE_EXT;
    if (!s_block_addressed && !cmd(16, BLOCK, 0, r)) return 0;
    set_clock(HZ_DATA);
    s_counted = 1;
    sdhost.ready = 1;
    return 1;
}
