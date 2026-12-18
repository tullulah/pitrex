/* p9emmc.c — the SDIO host ether4330.c drives through its `sdio` interface: the Pi's Arasan
 * controller (EMMC) on GPIO 34-39, polled.
 *
 * The register sequence is Plan 9's bcm/emmc.c (Richard Miller) as Circle carries it in
 * addon/wlan/emmc.c — the same commands' flags, the same order of writes, the same places
 * where the host follows the card (clock up after CMD7, four data lines when the driver
 * writes the card's bus-width register). What differs, and why:
 *
 *   - NO INTERRUPTS AND NO DMA. emmc.c moves data with DMA on this controller and sleeps
 *     on interrupts. Here the data goes through the DATA register a block at a time,
 *     waiting for the controller's read-ready / write-ready bit before each block (the
 *     loop emmc.c has for the Pi 5), and every wait is a bounded poll of INTERRUPT.
 *   - NOTHING HERE SWITCHES PROCESS, except the wait for the card's interrupt
 *     (sdiocardintr). So a command and its data phase are one uninterrupted piece.
 *   - EVERY LOOP ON A HARDWARE BIT HAS A TIMEOUT and fails with error(Eio) after printing
 *     which bit and the registers.
 *   - THE WATCHDOG (p9compat.h): a command issued when the driver has made no progress for
 *     P9_STUCK_MS fails without going out, which is how the driver's own unbounded
 *     register-polling loops end.
 */
#include "p9compat.h"
#include "uvm2_pitrex.h"

uint32_t uvm2_now_us(void);
int32_t  lib_bcm2835_vc_get_clock_rate(uint32_t id);       /* the baremetal library */

#define PERI        UVM2_PITREX_PERI_BASE
#define GPIO(off)   (*(volatile uint32_t *)(PERI + 0x200000u + (off)))
#define GPFSEL(n)   GPIO(4u * (n))
#define GPPUD       GPIO(0x94u)
#define GPPUDCLK(n) GPIO(0x98u + 4u * (n))
#define EMMCREGS    ((volatile uint32_t *)(PERI + 0x300000u))

enum {
    Extfreq  = 100 * Mhz,   /* the base clock assumed when the firmware does not say */
    Initfreq = 400000,      /* identification */
    SDfreq   = 25 * Mhz,    /* once the card is selected */
    DTO      = 14,          /* data timeout exponent (emmc.c's) */

    GoIdle = 0, MMCSelect = 7, IORWdirect = 52, IORWextended = 53,
};

enum {
    /* registers, as word indices */
    Blksizecnt = 0x04 >> 2, Arg1 = 0x08 >> 2, Cmdtm = 0x0c >> 2, Resp0 = 0x10 >> 2,
    Data = 0x20 >> 2, Status = 0x24 >> 2, Control0 = 0x28 >> 2, Control1 = 0x2c >> 2,
    Interrupt = 0x30 >> 2, Irptmask = 0x34 >> 2, Irpten = 0x38 >> 2,

    /* Control0 */
    Hispeed = 1 << 2, Dwidth4 = 1 << 1,

    /* Control1 */
    Srstdata = 1 << 26, Srstcmd = 1 << 25, Srsthc = 1 << 24, Datatoshift = 16,
    Clkfreq8shift = 8, Clkfreq8mask = 0xFF00, Clkfreqms2shift = 6, Clkfreqms2mask = 0xC0,
    Clkgendiv = 0 << 5, Clken = 1 << 2, Clkstable = 1 << 1, Clkintlen = 1 << 0,

    /* Cmdtm */
    Indexshift = 24, Isdata = 1 << 21, Ixchken = 1 << 20, Crcchken = 1 << 19,
    Respmask = 3 << 16, Respnone = 0 << 16, Resp48 = 2 << 16, Resp48busy = 3 << 16,
    Multiblock = 1 << 5, Host2card = 0 << 4, Card2host = 1 << 4, Blkcnten = 1 << 1,

    /* Interrupt */
    Ctoerr = 1 << 16, Err = 1 << 15, Cardintr = 1 << 8, Cardinsert = 1 << 6,
    Readrdy = 1 << 5, Writerdy = 1 << 4, Datadone = 1 << 1, Cmddone = 1 << 0,

    /* Status */
    Bufread = 1 << 11, Bufwrite = 1 << 10,      /* (not in Broadcom's datasheet; SDHCI's) */
    Datinhibit = 1 << 1, Cmdinhibit = 1 << 0,
};

/* how long each wait may last */
#define RESET_US      100000u       /* a reset bit clearing itself */
#define CMD_US       1000000u       /* a command's completion (emmc.c: one second) */
#define BUSY_US       500000u       /* the busy after CMD7 (emmc.c: 3 s, and only a remark) */
#define BLOCK_US     1000000u       /* a block's read-ready / write-ready (emmc.c: 1 s) */
#define DATADONE_US  1000000u       /* the end of the data phase (emmc.c: 3 s) */
#define CARDINTR_POLL_MS    10u     /* sdiocardintr: then let the driver ask the chip */

/* the commands the driver sends (emmc.c's table, the SDIO part); 0 = not one of them */
static uint32_t cmdinfo(uint32_t cmd)
{
    switch (cmd) {
    case 0:  return Ixchken;
    case 3:  return Resp48 | Ixchken | Crcchken;
    case 5:  return Resp48;
    case 7:  return Resp48busy | Ixchken | Crcchken;
    case 52: return Resp48 | Ixchken | Crcchken;
    case 53: return Resp48 | Ixchken | Crcchken | Isdata;
    default: return 0;
    }
}

static struct {
    int      fastclock;
    uint32_t extclk;
    int      blksize;
} emmc;
struct p9_sdio_stats p9_sdio_stats;

static void WR(int reg, uint32_t val)
{
    /* the controller loses a write that follows another too closely (two SD clocks) */
    microdelay(emmc.fastclock ? 2 : 20);
    EMMCREGS[reg] = val;
}

/* waits for (reg & mask) == want; 1 if it came within `us` */
static int wait_reg(int reg, uint32_t mask, uint32_t want, uint32_t us)
{
    const uint32_t t0 = uvm2_now_us();
    while ((EMMCREGS[reg] & mask) != want)
        if ((uint32_t)(uvm2_now_us() - t0) > us) return 0;
    return 1;
}
/* waits for any of `mask` in INTERRUPT; returns the register (without those bits on timeout) */
static uint32_t wait_intr(uint32_t mask, uint32_t us)
{
    const uint32_t t0 = uvm2_now_us();
    uint32_t i;
    while (((i = EMMCREGS[Interrupt]) & mask) == 0)
        if ((uint32_t)(uvm2_now_us() - t0) > us) break;
    return i;
}

/* ── GPIO ───────────────────────────────────────────────────────────────────────────── */
void gpiosel(unsigned pin, enum gpio_mode_t mode)
{
    const uint32_t shift = (pin % 10u) * 3u;
    if (p9_hooks.stage && pin == 48) p9_hooks.stage("SDIO", "PINS");
    GPFSEL(pin / 10u) = (GPFSEL(pin / 10u) & ~(7u << shift)) | ((uint32_t)mode << shift);
}
static void gpiopull(unsigned pin, uint32_t mode)
{
    GPPUD = mode;
    microdelay(150);
    GPPUDCLK(pin / 32u) = 1u << (pin % 32u);
    microdelay(150);
    GPPUD = 0;
    GPPUDCLK(pin / 32u) = 0;
}
void gpiopulloff(unsigned pin) { gpiopull(pin, 0); }
void gpiopullup(unsigned pin)  { gpiopull(pin, 2); }

unsigned getclkrate(unsigned clk)
{
    const int32_t hz = lib_bcm2835_vc_get_clock_rate(clk);
    return hz > 0 ? (unsigned)hz : 0;
}

/* ── the controller ─────────────────────────────────────────────────────────────────── */
static uint32_t clkdiv(uint32_t d)
{
    uint32_t v = (d << Clkfreq8shift) & Clkfreq8mask;
    v |= ((d >> 8) << Clkfreqms2shift) & Clkfreqms2mask;
    return v;
}

static void emmcclk(uint32_t freq)
{
    uint32_t div = emmc.extclk / (freq << 1);
    if (div == 0 || emmc.extclk / (div << 1) > freq) div++;
    if (div > 0x3FFu) div = 0x3FFu;
    WR(Control1, clkdiv(div) | DTO << Datatoshift | Clkgendiv | Clken | Clkintlen);
    int i;
    for (i = 0; i < 1000; i++) {
        delay(1);
        if (EMMCREGS[Control1] & Clkstable) break;
    }
    if (i == 1000) print("emmc: can't set clock to %u", (unsigned)freq);
    p9_sdio_stats.hz = freq;
}

static int emmcinit(void)
{
    uint32_t clk = getclkrate(ClkEmmc);
    if (p9_hooks.stage) p9_hooks.stage("HOST", "RESET");
    if (clk == 0) {
        clk = Extfreq;
        print("emmc: assuming external clock %u Mhz", (unsigned)(clk / 1000000u));
    }
    emmc.extclk = clk;
    emmc.fastclock = 0;
    p9_sdio_stats.base_hz = clk;
    WR(Control1, Srsthc);
    delay(10);
    if (!wait_reg(Control1, Srsthc, 0, RESET_US)) {
        print("emmc: host reset stays set: control1 %x", (unsigned)EMMCREGS[Control1]);
        error(Eio);
    }
    WR(Control1, Srstdata);
    delay(10);
    WR(Control1, 0);
    return 0;
}

static int emmcinquiry(char *inquiry, int inqlen)
{
    return snprint(inquiry, (size_t)inqlen, "Arasan eMMC SD Host Controller");
}

static void emmcenable(void)
{
    if (p9_hooks.stage) p9_hooks.stage("HOST", "CLOCK");
    emmcclk(Initfreq);
    WR(Irpten, 0);          /* nothing is delivered to the CPU: every bit is polled */
    WR(Irptmask, ~0u);      /* ...but every bit is latched in INTERRUPT */
    WR(Interrupt, ~0u);
}

/* The card's interrupt (the chip has something for us). The driver's reader calls this
 * with wait = 1 when it has read everything, then asks the chip (CCCR's pending register)
 * and comes back here if that says no.
 *
 * It ALWAYS gives the other processes a turn when asked to wait — if the controller's bit
 * were stuck on, the reader would otherwise spin without ever letting the others run. And it
 * returns after CARDINTR_POLL_MS even with no interrupt: if this controller never shows
 * the bit (four data lines, nothing enabled at the CPU), the driver's own question to the
 * chip still finds the data, a little later. p9_sdio_stats says which of the two happens. */
int sdiocardintr(int wait)
{
    uint32_t i;
    WR(Interrupt, Cardintr);
    if (!wait) {
        i = EMMCREGS[Interrupt] & Cardintr;
        if (i) { p9_sdio_stats.cardintrs++; WR(Interrupt, Cardintr); }
        return (int)i;
    }
    const uint32_t t0 = p9_ms();
    do {
        p9_yield();
        i = EMMCREGS[Interrupt] & Cardintr;
    } while (i == 0 && (uint32_t)(p9_ms() - t0) < CARDINTR_POLL_MS);
    if (i) { p9_sdio_stats.cardintrs++; WR(Interrupt, Cardintr); }
    else p9_sdio_stats.polls++;
    return (int)i;
}

static void cmd_failed(uint32_t cmd, uint32_t arg, uint32_t intr)
{
    p9_sdio_stats.errors++;
    p9_sdio_stats.err_cmd = cmd;
    p9_sdio_stats.err_arg = arg;
    p9_sdio_stats.err_intr = intr;
    p9_sdio_stats.err_stat = EMMCREGS[Status];
}

static int emmccmd(u32int cmd, u32int arg, u32int *resp)
{
    volatile uint32_t *r = EMMCREGS;
    uint32_t c, i;

    p9_sdio_stats.cmds++;
    p9_sdio_stats.last_cmd = cmd;
    p9_sdio_stats.last_arg = arg;
    if (p9_stuck()) {
        /* (see THE WATCHDOG in p9compat.h; the screen's SD line has the command it cut) */
        cmd_failed(cmd, arg, 0xFFFFFFFFu);
        error("stuck: 8 s polling the chip");
    }
    c = cmdinfo(cmd);
    if (c == 0 && cmd != 0) {
        print("emmc: cmd %u is not an SDIO one", (unsigned)cmd);
        error(Eio);
    }
    c |= cmd << Indexshift;
    if (cmd == IORWextended) {
        if (arg & (1u << 31)) c |= Host2card;
        else                  c |= Card2host;
        if ((r[Blksizecnt] & 0xFFFF0000u) != 0x10000u) c |= Multiblock | Blkcnten;
    }
    /* GoIdle is a new card: back to one data line and the identification clock */
    if (cmd == GoIdle) {
        WR(Control0, r[Control0] & ~(uint32_t)(Dwidth4 | Hispeed));
        emmc.fastclock = 0;
        p9_sdio_stats.width4 = 0;
        emmcclk(Initfreq);
    }
    if (r[Status] & Cmdinhibit) {
        print("emmccmd: need to reset Cmdinhibit intr %x stat %x", (unsigned)r[Interrupt], (unsigned)r[Status]);
        WR(Control1, r[Control1] | Srstcmd);
        if (!wait_reg(Control1, Srstcmd, 0, RESET_US) || !wait_reg(Status, Cmdinhibit, 0, RESET_US)) {
            cmd_failed(cmd, arg, r[Interrupt]);
            print("emmc: Cmdinhibit stays: ctl1 %x stat %x", (unsigned)r[Control1], (unsigned)r[Status]);
            error(Eio);
        }
    }
    if ((r[Status] & Datinhibit) && ((c & Isdata) || (c & Respmask) == Resp48busy)) {
        print("emmccmd: need to reset Datinhibit intr %x stat %x", (unsigned)r[Interrupt], (unsigned)r[Status]);
        WR(Control1, r[Control1] | Srstdata);
        if (!wait_reg(Control1, Srstdata, 0, RESET_US) || !wait_reg(Status, Datinhibit, 0, RESET_US)) {
            cmd_failed(cmd, arg, r[Interrupt]);
            print("emmc: Datinhibit stays: ctl1 %x stat %x", (unsigned)r[Control1], (unsigned)r[Status]);
            error(Eio);
        }
    }
    WR(Arg1, arg);
    if ((i = (r[Interrupt] & ~(uint32_t)Cardintr)) != 0) {
        if (i != Cardinsert) print("emmc: before command, intr was %x", (unsigned)i);
        WR(Interrupt, i);
    }
    WR(Cmdtm, c);
    i = wait_intr(Cmddone | Err, CMD_US);
    if ((i & (Cmddone | Err)) != Cmddone) {
        cmd_failed(cmd, arg, i);
        if ((i & ~(uint32_t)(Err | Cardintr)) != Ctoerr)
            print("emmc: cmd %x arg %x error intr %x stat %x", (unsigned)c, (unsigned)arg, (unsigned)i, (unsigned)r[Status]);
        WR(Interrupt, i);
        if (r[Status] & Cmdinhibit) {
            WR(Control1, r[Control1] | Srstcmd);
            wait_reg(Control1, Srstcmd, 0, RESET_US);
        }
        error(Eio);
    }
    WR(Interrupt, i & ~(uint32_t)(Datadone | Readrdy | Writerdy));
    switch (c & Respmask) {
    case Resp48:
    case Resp48busy:
        resp[0] = r[Resp0];
        break;
    default:
        resp[0] = 0;
        break;
    }
    if ((c & Respmask) == Resp48busy) {
        i = wait_intr(Datadone | Err, BUSY_US);
        if ((i & Datadone) == 0) print("emmcio: no Datadone after CMD%u", (unsigned)cmd);
        if (i & Err) print("emmcio: CMD%u error interrupt %x", (unsigned)cmd, (unsigned)i);
        WR(Interrupt, i & ~(uint32_t)Cardintr);
    }
    /* once the card is selected, the faster clock */
    if (cmd == MMCSelect) {
        delay(1);
        emmcclk(SDfreq);
        delay(1);
        emmc.fastclock = 1;
    }
    /* the driver wrote the card's bus-width register (function 0, address 7): follow it */
    if (cmd == IORWdirect && (arg & ~0xFFu) == (1u << 31 | 0u << 28 | 7u << 9)) {
        switch (arg & 0x3u) {
        case 0:
            WR(Control0, r[Control0] & ~(uint32_t)Dwidth4);
            p9_sdio_stats.width4 = 0;
            break;
        case 2:
            WR(Control0, r[Control0] | Dwidth4);
            p9_sdio_stats.width4 = 1;
            break;
        }
    }
    return 0;
}

static void emmciosetup(int write, void *buf, int bsize, int bcount)
{
    USED(write);
    USED(buf);
    emmc.blksize = bsize;
    WR(Blksizecnt, (uint32_t)bcount << 16 | (uint32_t)bsize);
}

static void data_failed(const char *what, int write, uint32_t intr)
{
    p9_sdio_stats.data_errors++;
    p9_sdio_stats.err_cmd = p9_sdio_stats.last_cmd;
    p9_sdio_stats.err_arg = p9_sdio_stats.last_arg;
    p9_sdio_stats.err_intr = intr;
    p9_sdio_stats.err_stat = EMMCREGS[Status];
    print("emmcio: %s %s intr %x stat %x", write ? "wr" : "rd", what, (unsigned)intr, (unsigned)EMMCREGS[Status]);
    WR(Interrupt, intr & ~(uint32_t)Cardintr);
    /* leave the data circuit clean for the next transfer */
    WR(Control1, EMMCREGS[Control1] | Srstdata);
    wait_reg(Control1, Srstdata, 0, RESET_US);
    error(Eio);
}

/* Waits until the controller's buffer holds a block to read (or has room for one to
 * write), or an error. Two signs are accepted, whichever comes first:
 *   - the latched read-ready / write-ready bit of INTERRUPT (what emmc.c's Pi 5 loop uses);
 *   - the LEVEL in STATUS (buffer read / write enable), which is what Linux's sdhci PIO
 *     loop reads. The latched bit is set on the level's rising edge only: if the
 *     controller's FIFO takes the next small block (function 1's are 64 bytes) before the
 *     previous one is drained, the level never falls and no new edge comes.
 * Returns INTERRUPT (card interrupt masked out), with `mask` forced on when it was the
 * level that said ready; `mask` is absent only on a timeout. */
static uint32_t wait_block(uint32_t mask, uint32_t level)
{
    volatile uint32_t *r = EMMCREGS;
    const uint32_t t0 = uvm2_now_us();
    for (;;) {
        const uint32_t i = r[Interrupt] & ~(uint32_t)Cardintr;
        if (i & (mask | Err)) return i;
        if (r[Status] & level) return i | mask;
        if ((uint32_t)(uvm2_now_us() - t0) > BLOCK_US) return i;
    }
}

/* The data phase of the CMD53 just sent: `len` bytes, a block (emmc.blksize) at a time.
 * The ready bit is acknowledged ALONE and BEFORE the block is moved, so a data-done that
 * came with the last block's is still there for the wait that follows, and the ready of
 * the next block cannot be wiped. */
static void emmcio(int write, uchar *buf, int len)
{
    volatile uint32_t *r = EMMCREGS;
    const uint32_t mask = write ? Writerdy : Readrdy;
    const uint32_t level = write ? Bufwrite : Bufread;
    uint32_t i, w;

    if ((len & 3) != 0 || emmc.blksize <= 0) {
        print("emmcio: bad length %d blksize %d", len, emmc.blksize);
        error(Eio);
    }
    while (len > 0) {
        i = wait_block(mask, level);
        if (i & Err) data_failed("error", write, i);
        if ((i & mask) == 0) data_failed("block timeout", write, i);
        r[Interrupt] = mask;
        const int bytes = len < emmc.blksize ? len : emmc.blksize;
        for (int k = 0; k < bytes; k += 4) {
            if (write) {
                memcpy(&w, buf + k, 4);
                r[Data] = w;
            } else {
                w = r[Data];
                memcpy(buf + k, &w, 4);
            }
        }
        buf += bytes;
        len -= bytes;
    }
    i = wait_intr(Datadone | Err, DATADONE_US) & ~(uint32_t)Cardintr;
    if (i & Err) data_failed("end error", write, i);
    if ((i & Datadone) == 0) data_failed("no datadone", write, i);
    WR(Interrupt, i);
}

SDio sdio = {
    "emmc",
    emmcinit,
    emmcenable,
    emmcinquiry,
    emmccmd,
    emmciosetup,
    emmcio,
};
