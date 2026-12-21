/* bt.c — the Bluetooth half of the Pi's radio chip, from the monitor.
 *
 * The chip's Bluetooth side is a controller behind a serial port, on GPIO 30-33 (CTS, RTS,
 * TXD, RXD), with its own enable line (BT_ON, GPIO 42 on the Zero 2 W; the WiFi side's is
 * 41). What goes over it is HCI in its UART framing (H4: one byte of packet type, then the
 * packet). Hardware flow control is on, so a port that is only looked at now and then
 * loses nothing: the chip waits.
 *
 * WHICH OF THE PI'S TWO SERIAL PORTS: THE MINI UART (function ALT5 on those pins), not the
 * PL011 (ALT3) that Linux uses. The PL011 is the board library's debug console: every
 * program sets it up again as it starts (pi_support.c, RPI_AuxPL011UartInit: 921600, flow
 * control OFF, on GPIO 14/15) and prints to it. With Bluetooth on the PL011 that start-up
 * took the flow control away under a running link, and the chip, sent sound faster than
 * it could take it, stopped answering: the speaker connected, played while the menu was
 * up, and went silent for good the moment a game was started (console, 2026-12-07).
 * Nothing in the library touches the mini UART.
 *
 * The controller comes out of reset running its ROM, which says who it is ("BCM43430B0" on
 * the Zero 2 W: HCI 4.2, Broadcom). Its maker's patch file for that name (.hcd, from
 * Raspberry Pi's bluez-firmware) is a list of HCI commands, [opcode, length, parameters]
 * one after another: writes to its RAM and, last, the one that starts what was written.
 */
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "p9compat.h"
#include "sdio.h"
#include "netmon.h"
#include "sbc.h"
#include "uvm2_pitrex_sound.h"
#include "uvm2_pitrex_pad.h"

void netlog(const char *fmt, ...);
uint32_t uvm2_now_us(void);

#include "uvm2_pitrex.h"     /* UVM2_PITREX_PERI_BASE: the Zero's 0x20000000, the Zero 2's 0x3F000000 */
#define AUX(off)    (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x215000u + (off)))
enum { AUX_ENABLES = 0x04, MU_IO = 0x40, MU_IER = 0x44, MU_IIR = 0x48, MU_LCR = 0x4C, MU_MCR = 0x50, MU_LSR = 0x54, MU_CNTL = 0x60, MU_STAT = 0x64, MU_BAUD = 0x68,
       AUX_ENABLE_MINI_UART = 1u << 0,
       IIR_CLEAR_FIFOS = 6, LCR_8BIT = 3,
       CNTL_RX = 1u << 0, CNTL_TX = 1u << 1, CNTL_RTS_FLOW = 1u << 2, CNTL_CTS_FLOW = 1u << 3, CNTL_RTS_LOW = 1u << 6, CNTL_CTS_LOW = 1u << 7,
       MCR_RTS_LOW = 1u << 1, LSR_OVERRUN = 1u << 1,
       STAT_RX_HAS = 1u << 0, STAT_TX_ROOM = 1u << 1, STAT_TX_DONE = 1u << 9,
       PIN_CTS = 30, PIN_RTS = 31, PIN_TXD = 32, PIN_RXD = 33, PIN_LPO = 43, FN_ALT5 = 2,
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
       PIN_BT_ON = 42,                  /* the Zero 2 W */
#else
       PIN_BT_ON = 45,                  /* the Zero W (Raspberry Pi's device tree: bcm2708-rpi-bt.dtsi) */
#endif
       H4_COMMAND = 1, H4_ACL = 2, H4_EVENT = 4, EV_COMMAND_COMPLETE = 0x0E, EV_COMMAND_STATUS = 0x0F,
       BAUD_AFTER_RESET = 115200,       /* the chip's own, until it is told another */
#ifdef NETMON_LOCAL
       BAUD_WORKING = 3000000,          /* the first Zero (uart_init, below): what Linux runs this chip's port at there
                                         * (bcm2708-rpi-bt.dtsi, max-speed), and the PL011's clock of 48 MHz / 16 */
#else
       BAUD_WORKING = 921600,           /* sound is ~25 KB a second: ten times what the first carries */
#endif
       BAUD_SAFE = 921600,              /* tried if the chip does not answer at the working one */
       CORE_HZ_CANDIDATES = 3,
       TX_SPIN_US = 2000 };             /* twenty times a full queue's time: past it, it is flow control */
enum { OP_SET_BAUD = 0xFC18, OP_READ_BUFFER_SIZE = 0x1005, EV_COMPLETED_PACKETS = 0x13,
       OP_DOWNLOAD_MINIDRIVER = 0xFC2E, OP_LAUNCH_RAM = 0xFC4E,
       PATCH_SETTLE_MS = 50, PATCH_LAUNCH_MS = 300 };    /* Linux's btbcm waits: after the minidriver, after the launch */
enum { OP_INQUIRY = 0x0401, OP_SET_EVENT_MASK = 0x0C01, OP_WRITE_INQUIRY_MODE = 0x0C45,
       OP_LE_SET_SCAN_PARAMS = 0x200B, OP_LE_SET_SCAN_ENABLE = 0x200C,
       EV_INQUIRY_COMPLETE = 0x01, EV_INQUIRY_RESULT = 0x02, EV_INQUIRY_RESULT_RSSI = 0x22, EV_INQUIRY_RESULT_EXT = 0x2F,
       EV_LE_META = 0x3E, LE_ADVERTISING_REPORT = 0x02,
       AD_FLAGS = 0x01, AD_UUID16_SOME = 0x02, AD_UUID16_ALL = 0x03, AD_NAME_SHORT = 0x08, AD_NAME = 0x09, AD_APPEARANCE = 0x19,
       INQUIRY_UNITS = 8,               /* x 1.28 s */
       COD_MAJOR_AUDIO = 4, COD_MAJOR_PERIPHERAL = 5, COD_MINOR_JOYSTICK = 1, COD_MINOR_GAMEPAD = 2,
       APPEARANCE_JOYSTICK = 0x03C3, APPEARANCE_GAMEPAD = 0x03C4,
       SEEN_MAX = NETMON_BT_DEVICES };
enum { OP_RESET = 0x0C03, OP_READ_LOCAL_NAME = 0x0C14, OP_READ_LOCAL_VERSION = 0x1001, OP_READ_BD_ADDR = 0x1009 };

static struct { uint32_t rx_bytes, tx_bytes, rx_dropped, events; int up; uint32_t rx_overruns; } bt;
/* A DEVICE IS TOLD BEFORE THE RADIO GOES OFF. The monitor's life ends whenever core 0 wants
 * something else of it (a network lost and joined again, too), and a speaker whose link
 * just stops answering goes on believing in it for many seconds, deaf to the call of the
 * next life: three calls 20 s apart all failed (console, 2026-12-07). netsvc.c sets
 * bt_leaving and waits LEAVE_MS at most for bt_left. */
volatile int bt_leaving, bt_left;
enum { LEAVE_MS = 400 };

/* What was found, kept as text too: the log's lines go out once and may find nobody
 * listening; this can be read from the Mac at any time (tools/wifimem.py, bt_report). */
char bt_report[4096];
static void say(const char *fmt, ...)
{
    const size_t at = strlen(bt_report);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(bt_report + at, sizeof bt_report - at - 1, fmt, ap);
    va_end(ap);
    netlog("%s", bt_report + at);
    if (strlen(bt_report) < sizeof bt_report - 2) strcat(bt_report, "\n");
}

static void status(int state, const char *text)
{
    struct netmon_table *t = NETMON;
    memset(t->bt_status, 0, sizeof t->bt_status);
    strncpy(t->bt_status, text, sizeof t->bt_status - 1);
    t->bt_state = (uint32_t)state;
}

static int never(void *a) { (void)a; return 0; }
static void tx_kick(void);
static void nap(unsigned ms) { static Rendez r; tx_kick(); tsleep(&r, never, 0, ms); }
static uint32_t s_baud_working = BAUD_WORKING;

/* The mini UART's clock is the VPU's core clock, which the firmware sets and core 0 can ask
 * for (the table's core_hz). Until a menu that does is on the card: the Zero 2 W's 400 MHz,
 * and if the chip does not answer at that, the other two a Pi may have. */
static const uint32_t core_hz_guess[CORE_HZ_CANDIDATES] = { 400000000u, 250000000u, 500000000u };
static uint32_t s_core_hz;
/* The flow control's bits in MU_CNTL. The two lines are active low, and which way round the
 * register's "assert level" bits mean that is found by trying (bt_worker): 0 until then,
 * which is no flow control at all — enough for the few bytes of a first answer. */
static uint32_t s_flow;

#ifdef NETMON_LOCAL
/* ── THE FIRST ZERO'S PORT: THE PL011, ITS SENDING BY DMA. ──
 * One core draws, plays and does this. On the mini UART (below, the Zero 2's) a sound
 * packet is 430 bytes each waited for, 4.7 ms of every 14.5 at 921600: the menu flickered
 * from the moment a speaker connected (console, 2026-12-18). The mini UART cannot be fed by
 * DMA and the PL011 can, so here tx() only writes memory and the DMA engine does the
 * waiting, the chip's CTS included.
 *
 * Receiving stays by hand: the port holds 16 bytes, then RTS makes the chip wait until the
 * next turn, and a byte is 3.3 us at the working speed.
 *
 * WHY THE ZERO 2 DOES NOT (this file's head): every program sets the PL011 up again as it
 * starts. There that happens under a monitor that goes on running; here the monitor only
 * runs when it is called, so it can step aside: bt_port_park() before one program gives way
 * to another, and the next turn takes the port back (bt_port_resume). Parked, the pins are
 * plain outputs: RTS high (the chip keeps what it has), TXD high (an idle line), so
 * whatever is done to the PL011 meanwhile reaches nobody. */
#define PL011(off)   (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x201000u + (off)))
#define DMA5(off)    (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x007500u + (off)))   /* channel 5: one the firmware leaves to the ARM */
#define DMA_ENABLE   (*(volatile uint32_t *)(UVM2_PITREX_PERI_BASE + 0x007FF0u))
#define BUS_RAM      0x40000000u    /* this RAM as the DMA engine sees it, through the L2 cache the ARM uses here (pi_support.h, GPU_CACHED_BASE) */
#define BUS_PL011_DR 0x7E201000u
enum { PL_DR = 0x00, PL_RSR = 0x04, PL_FR = 0x18, PL_IBRD = 0x24, PL_FBRD = 0x28, PL_LCRH = 0x2C, PL_CR = 0x30, PL_IFLS = 0x34, PL_IMSC = 0x38, PL_ICR = 0x44, PL_DMACR = 0x48,
       FR_BUSY = 1u << 3, FR_RX_EMPTY = 1u << 4, LCRH_8BIT_FIFO = 7u << 4,
       CR_ON = 1u << 0, CR_TX = 1u << 8, CR_RX = 1u << 9, CR_RTS_FLOW = 1u << 14, CR_CTS_FLOW = 1u << 15,
       IFLS_RX_QUARTER = 1u << 3, IFLS_TX_HALF = 2u << 0,      /* RTS lets go at 4 bytes of the 16: room for what the chip had begun */
       DMACR_TX = 1u << 1, RSR_OVERRUN = 1u << 3,
       DMA_CS = 0x00, DMA_CONBLK = 0x04, DMA_CS_ACTIVE = 1u << 0, DMA_CS_END = 1u << 1, DMA_CS_RESET = 1u << 31,
       TI_WAIT_RESP = 1u << 3, TI_DEST_DREQ = 1u << 6, TI_SRC_INC = 1u << 8, TI_DREQ_UART_TX = 12u << 16,
       FN_ALT3 = 7, FN_ALT0 = 4, PIN_HEADER_TXD = 14, PIN_HEADER_RXD = 15,
       PL011_HZ_USUAL = 48000000,       /* (the firmware's, when it was not asked) */
       LINE = 32,                       /* the ARM1176's cache line */
       TXQ = 8192 };                    /* bytes waiting to be sent, one word each (the engine writes whole words): a power of two */
struct dma_block { uint32_t info, from, to, bytes, stride, next, spare[2]; } __attribute__((aligned(32)));
static struct dma_block s_dma[2];
static uint32_t s_txq[TXQ] __attribute__((aligned(32)));
static uint32_t s_tx_head, s_tx_tail, s_tx_flying;      /* written; sent; given to the engine from the tail */
static uint32_t s_baud_now;                             /* the port's speed while it is ours; 0: not set up */
static int s_parked;
static uint8_t s_held[256];                             /* what had come in when the port was parked */
static int s_held_n, s_held_at;

static void to_ram(const void *p, uint32_t n)           /* the data cache's lines of [p, p+n) written out, and done */
{
    for (uintptr_t a = (uintptr_t)p & ~(uintptr_t)(LINE - 1); a < (uintptr_t)p + n; a += LINE) __asm__ volatile("mcr p15, 0, %0, c7, c10, 1" :: "r"(a) : "memory");
    __asm__ volatile("mcr p15, 0, %0, c7, c10, 4" :: "r"(0) : "memory");
}
static void tx_landed(void)
{
    if (s_tx_flying && !(DMA5(DMA_CS) & DMA_CS_ACTIVE)) { s_tx_tail += s_tx_flying; s_tx_flying = 0; }
}
/* What waits, handed to the engine: as one piece, or two where the queue wraps. */
static void tx_kick(void)
{
    if (s_parked || !s_baud_now) return;
    tx_landed();
    const uint32_t n = s_tx_head - s_tx_tail;
    if (s_tx_flying || !n) return;
    const uint32_t at = s_tx_tail & (TXQ - 1u), first = n < TXQ - at ? n : TXQ - at;
    for (int k = 0; k < 2; k++) {
        const uint32_t from = k ? 0u : at, count = k ? n - first : first;
        if (!count) break;
        s_dma[k] = (struct dma_block){ .info = TI_WAIT_RESP | TI_DEST_DREQ | TI_SRC_INC | TI_DREQ_UART_TX,
                                       .from = BUS_RAM | (uint32_t)(uintptr_t)&s_txq[from], .to = BUS_PL011_DR, .bytes = count * 4u };
        if (k) s_dma[0].next = BUS_RAM | (uint32_t)(uintptr_t)&s_dma[1];
        to_ram(&s_txq[from], count * 4u);
    }
    to_ram(s_dma, sizeof s_dma);
    s_tx_flying = n;
    DMA5(DMA_CS) = DMA_CS_END;                          /* (written 1: cleared) */
    DMA5(DMA_CONBLK) = BUS_RAM | (uint32_t)(uintptr_t)&s_dma[0];
    DMA5(DMA_CS) = DMA_CS_ACTIVE;
}
static void port_setup(uint32_t baud)
{
    const uint32_t hz = NETMON->uart_hz ? NETMON->uart_hz : PL011_HZ_USUAL, div = (hz * 4u + baud / 2u) / baud;     /* in 64ths: clock / (16 * baud) */
    PL011(PL_CR) = 0;
    PL011(PL_DMACR) = 0;
    PL011(PL_LCRH) = 0;                                 /* (the queues emptied) */
    PL011(PL_IMSC) = 0;
    PL011(PL_ICR) = 0x7FF;
    PL011(PL_IBRD) = div >> 6;
    PL011(PL_FBRD) = div & 63u;
    PL011(PL_IFLS) = IFLS_RX_QUARTER | IFLS_TX_HALF;
    PL011(PL_LCRH) = LCRH_8BIT_FIFO;
    PL011(PL_DMACR) = DMACR_TX;
    PL011(PL_CR) = CR_ON | CR_TX | CR_RX | CR_RTS_FLOW | CR_CTS_FLOW;
}
static void port_pins(void)
{
    /* the board library puts the same port on the header's pins: two inputs on one line */
    if (sdio_gpio_fsel(PIN_HEADER_TXD) == FN_ALT0) sdio_gpio_fn(PIN_HEADER_TXD, 0);
    if (sdio_gpio_fsel(PIN_HEADER_RXD) == FN_ALT0) sdio_gpio_fn(PIN_HEADER_RXD, 0);
    /* RTS LAST: it is what lets the chip speak, and it speaks within microseconds. With the
     * pins given in their order it went before RXD, the first bytes fell on a line nobody was
     * listening to, and everything after them was read out of step (console, 2026-12-18) */
    sdio_gpio_fn(PIN_RXD, FN_ALT3);
    sdio_gpio_fn(PIN_CTS, FN_ALT3);
    sdio_gpio_fn(PIN_TXD, FN_ALT3);
    sdio_gpio_fn(PIN_RTS, FN_ALT3);
}
static void uart_init(uint32_t baud)
{
    DMA_ENABLE |= 1u << 5;
    DMA5(DMA_CS) = DMA_CS_RESET;
    s_tx_head = s_tx_tail = s_tx_flying = 0;
    s_held_n = s_held_at = 0;
    s_parked = 0;
    port_setup(baud);
    s_baud_now = baud;
}
static void uart_pins(void) { port_pins(); }
enum { UART_FLOW_WAYS = 1 };                            /* (RTS and CTS are the port's own, with no polarity to find) */
static void uart_flow(int way) { (void)way; }
static uint32_t uart_status(void) { return PL011(PL_FR); }
static int uart_overrun(void) { const uint32_t e = PL011(PL_RSR); if (e) PL011(PL_RSR) = 0; return (e & RSR_OVERRUN) != 0; }
static void uart_drain(void)
{
    enum { DRAIN_US = 100000 };
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < DRAIN_US; ) {
        tx_kick();
        if (s_tx_head == s_tx_tail && !(PL011(PL_FR) & FR_BUSY)) return;
    }
}
static int uart_has(void) { return s_held_at < s_held_n || (!s_parked && !(PL011(PL_FR) & FR_RX_EMPTY)); }
static int uart_get(void) { return s_held_at < s_held_n ? s_held[s_held_at++] : (int)(PL011(PL_DR) & 0xFFu); }

static int tx(const uint8_t *p, int n)
{
    const uint32_t t0 = uvm2_now_us();
    while (TXQ - (s_tx_head - s_tx_tail) < (uint32_t)n) {               /* (19 sound packets fit) */
        if ((uint32_t)(uvm2_now_us() - t0) > 500000u) return 0;         /* the chip holds CTS: it is not there */
        nap(1);
        tx_landed();
    }
    for (int i = 0; i < n; i++) s_txq[s_tx_head++ & (TXQ - 1u)] = p[i];
    bt.tx_bytes += (uint32_t)n;
    return 1;
}

/* ANOTHER PROGRAM IS ABOUT TO START: what was being sent goes out whole, what has come in is
 * kept, and the pins leave the port. */
void bt_port_park(void)
{
    enum { RTS_SETTLES_US = 300 };                      /* ninety bytes' time: what the chip had begun has come */
    if (!s_baud_now || s_parked) return;
    uart_drain();
    if (s_tx_flying) {                                  /* the chip did not take it: the engine stopped where it is */
        DMA5(DMA_CS) = DMA_CS_RESET;
        s_tx_tail += s_tx_flying;
        s_tx_flying = 0;
    }
    sdio_gpio_out(PIN_RTS, 1);
    if (s_held_at) { memmove(s_held, s_held + s_held_at, (size_t)(s_held_n - s_held_at)); s_held_n -= s_held_at; s_held_at = 0; }
    for (const uint32_t t0 = uvm2_now_us(); (uint32_t)(uvm2_now_us() - t0) < RTS_SETTLES_US; )
        if (!(PL011(PL_FR) & FR_RX_EMPTY) && s_held_n < (int)sizeof s_held) s_held[s_held_n++] = (uint8_t)PL011(PL_DR);
    sdio_gpio_out(PIN_TXD, 1);
    s_parked = 1;
}
/* A turn of the monitor begins: the port is ours again. */
void bt_port_resume(void)
{
    /* (or not parked, but set up by somebody since: the board library's has no flow control) */
    const uint32_t ours = CR_RTS_FLOW | CR_CTS_FLOW;
    if (!s_baud_now || (!s_parked && (PL011(PL_CR) & ours) == ours)) return;
    if (!s_parked) say("bt: the port had been taken: set up again");
    DMA_ENABLE |= 1u << 5;
    port_setup(s_baud_now);
    port_pins();
    s_parked = 0;
}
#else
static void uart_init(uint32_t baud)
{
    AUX(AUX_ENABLES) |= AUX_ENABLE_MINI_UART;
    AUX(MU_CNTL) = 0;
    AUX(MU_IER) = 0;
    AUX(MU_LCR) = LCR_8BIT;
    AUX(MU_MCR) = MCR_RTS_LOW;                          /* (without the automatic flow: always ready) */
    AUX(MU_IIR) = IIR_CLEAR_FIFOS;
    AUX(MU_BAUD) = (s_core_hz + 4u * baud) / (8u * baud) - 1u;         /* baud = clock / (8 * (this + 1)) */
    AUX(MU_CNTL) = CNTL_RX | CNTL_TX | s_flow;
}
static void uart_drain(void)
{
    for (int i = 0; i < 200000 && !(AUX(MU_STAT) & STAT_TX_DONE); i++) { }
}
static int uart_has(void) { return (AUX(MU_STAT) & STAT_RX_HAS) != 0; }
static int uart_get(void) { return (int)(AUX(MU_IO) & 0xFFu); }

static int tx(const uint8_t *p, int n)
{
    for (int i = 0; i < n; i++) {
        const uint32_t t0 = uvm2_now_us();
        /* The port's queue is 8 bytes, gone in 90 us at the working speed: waiting for room
         * by giving the processor away (a millisecond at least) made 8 KB a second of a
         * port that carries 92, a third of what sound needs (console, 2026-12-07). So the
         * wait is here, and the processor is given away only when the chip is holding us. */
        while (!(AUX(MU_STAT) & STAT_TX_ROOM)) {
            const uint32_t waited = (uint32_t)(uvm2_now_us() - t0);
            if (waited > 500000u) return 0;                             /* the chip holds CTS: it is not there */
            if (waited > TX_SPIN_US) nap(1);
        }
        AUX(MU_IO) = p[i];
        bt.tx_bytes++;
    }
    return 1;
}
static void tx_kick(void) { }                           /* (each byte has gone when tx() returns) */
static void uart_pins(void) { for (int p = PIN_CTS; p <= PIN_RXD; p++) sdio_gpio_fn(p, FN_ALT5); }
/* the flow control, in the polarity that lets a command through and its answer back */
enum { UART_FLOW_WAYS = 4 };
static void uart_flow(int way)
{
    static const uint32_t ways[UART_FLOW_WAYS] = { CNTL_RTS_FLOW | CNTL_CTS_FLOW | CNTL_RTS_LOW | CNTL_CTS_LOW, CNTL_RTS_FLOW | CNTL_CTS_FLOW,
                                                   CNTL_RTS_FLOW | CNTL_CTS_FLOW | CNTL_RTS_LOW, CNTL_RTS_FLOW | CNTL_CTS_FLOW | CNTL_CTS_LOW };
    s_flow = ways[way];
    AUX(MU_CNTL) = CNTL_RX | CNTL_TX | s_flow;
}
static uint32_t uart_status(void) { return AUX(MU_STAT); }
static int uart_overrun(void) { return (AUX(MU_LSR) & LSR_OVERRUN) != 0; }      /* (reading it clears it) */
#endif

/* One byte, or -1 when `ms` went by without one. */
static uint32_t s_rx_at;                /* when the last byte was taken */
static int rx(unsigned ms)
{
    const uint32_t t0 = uvm2_now_us();
    while (!uart_has()) {
#ifdef NETMON_LOCAL
        /* ONE PACKET A TURN IS NOT ENOUGH: giving the processor away here is waiting for the
         * next frame, and the chip leaves a gap between one packet and the next. At 40 turns
         * a second its word that sound packets had gone came 40 times for 70 packets, and
         * half the sound was lost (console, 2026-12-18). So right after a packet the next
         * is waited for a moment; a turn with nothing to read does not pay it. */
        enum { RX_GAP_US = 150 };
        if ((uint32_t)(uvm2_now_us() - s_rx_at) < RX_GAP_US) continue;
#endif
        if ((uint32_t)(uvm2_now_us() - t0) > ms * 1000u) return -1;
        nap(1);
    }
    if (uart_overrun()) bt.rx_overruns++;
    bt.rx_bytes++;
    s_rx_at = uvm2_now_us();
    return uart_get();
}

static void on_event(int code, const uint8_t *p, int n);
static void on_acl(unsigned handle_flags, const uint8_t *d, int n);

/* One packet off the line. An event: its code is returned, its parameters in `p` (up to
 * `max`; `*n` is how many came). ACL data goes to on_acl and 0 is returned. -1 on a
 * time-out. Anything else on the line is dropped byte by byte. */
/* A byte in the middle of a packet: it is on its way (11 us each at the working speed), so
 * it is waited for HERE. The port holds 8, and giving the processor away each time it ran
 * dry (a millisecond at least) made 10 ms of an 84-byte packet: a controller's fifty
 * reports a second filled half of every second, the chip's word that sound packets had
 * gone waited behind them, and the sound got 26 of its 70 packets out (console,
 * 2026-12-07: jerks from the moment the controller connected). The same mistake as the
 * sending side's, see tx(). Past RX_SPIN_US the chip has stopped: then it is a wait. */
#ifdef NETMON_LOCAL
/* (here the port is only read in our turn and the chip is held by RTS outside it: a silence
 * this long inside a packet is a packet cut short, and waiting on would swallow the next) */
enum { RX_SPIN_US = 2000, RX_MORE_MS = 3 };
#else
enum { RX_SPIN_US = 2000, RX_MORE_MS = 100 };
#endif
static int rx_more(void)
{
    const uint32_t t0 = uvm2_now_us();
    while (!uart_has()) {
        const uint32_t waited = (uint32_t)(uvm2_now_us() - t0);
        if (waited > RX_MORE_MS * 1000u) return -1;
        if (waited > RX_SPIN_US) nap(1);
    }
    if (uart_overrun()) bt.rx_overruns++;
    bt.rx_bytes++;
    s_rx_at = uvm2_now_us();
    return uart_get();
}
#ifdef NETMON_LOCAL
/* OUT OF STEP: a byte lost and every one after it is taken for something else; lengths read
 * from the middle of a report are waited for, 13 ms of every frame, and nothing is understood
 * again (console, 2026-12-18: the controller and the speaker connected, and dead). The line has
 * no mark of where a packet starts but its silences: what comes is thrown away until it has
 * been quiet for a moment, and the next byte is a packet's first. */
static uint32_t s_resyncs, s_resync_said;
static int out_of_step(const char *why, unsigned a, unsigned b)
{
    enum { QUIET_US = 200, LIMIT_US = 20000, SAY_US = 1000000 };
    const uint32_t t0 = uvm2_now_us();
    for (uint32_t last = t0; (uint32_t)(uvm2_now_us() - last) < QUIET_US && (uint32_t)(uvm2_now_us() - t0) < LIMIT_US; )
        if (uart_has()) { (void)uart_get(); bt.rx_dropped++; last = uvm2_now_us(); }
    s_resyncs++;
    if (s_resyncs == 1 || (uint32_t)(t0 - s_resync_said) > SAY_US) {
        s_resync_said = t0;
        say("bt: the port out of step (%s %04x %u), found again: %lu times", why, a, b, (unsigned long)s_resyncs);
    }
    return 1;
}
static int link_of_handle(unsigned handle);
static void host_took(unsigned handle);
static void host_gives(void);
static int event_exists(int code) { return (code >= 0x01 && code <= 0x57) || code == 0xFF; }      /* (the last one the maker's) */
#else
#define out_of_step(why, a, b) 0
#define event_exists(code) 1
#define host_took(handle) ((void)0)
#define host_gives() ((void)0)
#endif
static int packet(uint8_t *p, int max, int *n, unsigned ms)
{
    static uint8_t acl[1100];
    for (;;) {
        int c;
next:                                   /* (what follows a packet cut short may be the answer waited for) */
        host_gives();
        c = rx(ms);
        if (c < 0) return -1;
        if (c == H4_EVENT) {
            const int code = rx_more(), len = rx_more();
            if (code < 0 || len < 0) { if (out_of_step("event", (unsigned)code, 0)) goto next; return -1; }
            if (!event_exists(code)) { (void)out_of_step("event", (unsigned)code, (unsigned)len); continue; }
            *n = 0;
            for (int i = 0; i < len; i++) {
                c = rx_more();
                if (c < 0) { if (out_of_step("event cut", (unsigned)code, (unsigned)len)) goto next; return -1; }
                if (i < max) p[(*n)++] = (uint8_t)c;
            }
            bt.events++;
            return code;
        }
        if (c == H4_ACL) {
            const int h0 = rx_more(), h1 = rx_more(), l0 = rx_more(), l1 = rx_more();
            if (h0 < 0 || h1 < 0 || l0 < 0 || l1 < 0) return -1;
            const int len = l0 | l1 << 8;
            int k = 0;
#ifdef NETMON_LOCAL
            if (len > (int)sizeof acl || link_of_handle((unsigned)(h0 | h1 << 8) & 0x0FFFu) < 0) { (void)out_of_step("data", (unsigned)(h0 | h1 << 8), (unsigned)len); continue; }
#endif
            for (int i = 0; i < len; i++) {
                c = rx_more();
                if (c < 0) { if (out_of_step("data cut", (unsigned)(h0 | h1 << 8), (unsigned)len)) goto next; return -1; }
                if (k < (int)sizeof acl) acl[k++] = (uint8_t)c;
            }
            on_acl((unsigned)(h0 | h1 << 8), acl, k);
            host_took((unsigned)(h0 | h1 << 8) & 0x0FFFu);
            return 0;
        }
        bt.rx_dropped++;
        (void)out_of_step("type", (unsigned)c, 0);
    }
}

/* A command sent, and nothing waited for: its answer comes as an event like any other. */
static int send(unsigned op, const uint8_t *params, int n)
{
    uint8_t pkt[4 + 255];
    pkt[0] = H4_COMMAND; pkt[1] = (uint8_t)op; pkt[2] = (uint8_t)(op >> 8); pkt[3] = (uint8_t)n;
    if (n) memcpy(pkt + 4, params, (size_t)n);
    return tx(pkt, 4 + n);
}

/* A command and its Command Complete: the return parameters (the status first) in `ret`,
 * their count returned; -1 if the chip did not answer, -2 if it answered with a Command
 * Status (a command that completes later). Whatever else arrives meanwhile is handled. */
static int command(unsigned op, const uint8_t *params, int n, uint8_t *ret, int max, unsigned ms)
{
    uint8_t ev[255];
    int got;
    if (!send(op, params, n)) return -1;
    for (;;) {
        const int code = packet(ev, sizeof ev, &got, ms);
        if (code < 0) return -1;
        if (code == 0) continue;
        if (code == EV_COMMAND_COMPLETE && got >= 3 && (unsigned)(ev[1] | ev[2] << 8) == op) {
            const int k = got - 3 < max ? got - 3 : max;
            memcpy(ret, ev + 3, (size_t)k);
            return k;
        }
        if (code == EV_COMMAND_STATUS && got >= 4 && (unsigned)(ev[2] | ev[3] << 8) == op) return -2;
        on_event(code, ev, got);
    }
}

/* One packet taken and handled, or `ms` gone by. */
/* Waiting, with whatever comes meanwhile taken in — and the sound kept going: every wait in
 * this file comes through here, and calling a controller that is switched off is fifteen
 * seconds of them. */
static void sound_while_waiting(void);
static void pump(unsigned ms)
{
    uint8_t ev[255];
    int n;
    const uint32_t t0 = uvm2_now_us();
    for (;;) {
        const uint32_t gone = (uint32_t)(uvm2_now_us() - t0) / 1000u;
        const unsigned left = gone >= ms ? 0 : ms - gone;
        const int code = packet(ev, sizeof ev, &n, left > 2 ? 2 : left);
        if (code > 0) { on_event(code, ev, n); return; }
        sound_while_waiting();
        if (left <= 2) return;
    }
}
/* Packets handled until `*flag` is not `while_it_is`, or `ms` went by. 1 if it changed. */
static int wait_change(const volatile int *flag, int while_it_is, unsigned ms)
{
    const uint32_t t0 = uvm2_now_us();
    while (*flag == while_it_is) {
        if ((uint32_t)(uvm2_now_us() - t0) > ms * 1000u) return 0;
        pump(20);
    }
    return 1;
}

static char s_rom_name[40];       /* what the chip's ROM calls itself: which patch it takes */
static void identity(const char *when)
{
    uint8_t r[255];
    int n = command(OP_READ_LOCAL_VERSION, 0, 0, r, sizeof r, 1000);
    if (n >= 9) say("bt: %s: HCI version %u revision %04x, LMP version %u subversion %04x, manufacturer %04x", when,
                    r[1], r[2] | r[3] << 8, r[4], r[7] | r[8] << 8, r[5] | r[6] << 8);
    n = command(OP_READ_LOCAL_NAME, 0, 0, r, sizeof r, 1000);
    if (n >= 2) {
        r[n < 250 ? n : 249] = 0; say("bt: %s: name \"%s\"", when, (const char *)r + 1);
        if (when[0] == 'r') { strncpy(s_rom_name, (const char *)r + 1, sizeof s_rom_name - 1); s_rom_name[sizeof s_rom_name - 1] = 0; }
    }
}

/* The patch file's commands, in order. 1 if the chip took them all. */
static int patch(const uint8_t *d, uint32_t len)
{
    uint8_t r[8];
    uint32_t at = 0, sent = 0;
    int n = command(OP_DOWNLOAD_MINIDRIVER, 0, 0, r, sizeof r, 1000);
    if (n < 1 || r[0] != 0) { say("bt: patch: the chip refused the download (%d)", n); return 0; }
    nap(PATCH_SETTLE_MS);
    while (at + 3u <= len) {
        const unsigned op = d[at] | d[at + 1] << 8, k = d[at + 2];
        if (at + 3u + k > len) break;
        n = command(op, d + at + 3, (int)k, r, sizeof r, 1000);
        if (n < 1 || r[0] != 0) { say("bt: patch: command %lu (%04x) at %lu -> %d status %d", (unsigned long)sent, op, (unsigned long)at, n, n > 0 ? r[0] : -1); return 0; }
        at += 3u + k;
        sent++;
        if (op == OP_LAUNCH_RAM) break;
    }
    say("bt: patch: %lu commands, %lu of %lu bytes", (unsigned long)sent, (unsigned long)at, (unsigned long)len);
    nap(PATCH_LAUNCH_MS);
    while (uart_has()) { (void)uart_get(); bt.rx_dropped++; }
    return at == len;
}

/* ── WHO IS AROUND: an inquiry (classic Bluetooth) again and again, and a scan for LE
 * advertisements all the time. Each device is said once, and once more when its name is
 * learned. A pad in pairing mode shows up in one of the two, which says which kind it is. ── */
static struct seen { uint8_t addr[6], le, named; } s_seen[SEEN_MAX];
static int s_seen_n;

/* a field of one type in EIR / advertising data ([length, type, bytes]...), or null */
static const uint8_t *field(const uint8_t *d, int len, int type, int *n)
{
    for (int i = 0; i + 1 < len && d[i]; i += d[i] + 1)
        if (i + 1 + d[i] <= len && d[i + 1] == type) { *n = d[i] - 1; return d + i + 2; }
    return 0;
}
static void found(int le, const uint8_t *addr, unsigned cod, int rssi, const uint8_t *data, int len)
{
    char name[40] = "", extra[48] = "";
    int n = 0, k;
    const uint8_t *f = field(data, len, AD_NAME, &n);
    if (!f) f = field(data, len, AD_NAME_SHORT, &n);
    if (f) { if (n > 39) n = 39; for (k = 0; k < n; k++) name[k] = f[k] >= 32 && f[k] < 127 ? (char)f[k] : '?'; name[n] = 0; }
    struct seen *s = 0;
    for (int i = 0; i < s_seen_n; i++) if (s_seen[i].le == le && !memcmp(s_seen[i].addr, addr, 6)) { s = &s_seen[i]; break; }
    if (s && (s->named || !name[0])) return;
    if (!s) {
        if (s_seen_n == SEEN_MAX) return;
        s = &s_seen[s_seen_n++];
        memcpy(s->addr, addr, 6); s->le = (uint8_t)le; s->named = 0;
        memset(&NETMON->bt_device[s - s_seen], 0, sizeof NETMON->bt_device[0]);
    }
    if (name[0]) s->named = 1;
    {   /* the same device in the table, for the menu */
        struct netmon_bt_device *d = &NETMON->bt_device[s - s_seen];
        int an = 0, un = 0, hid = 0;
        const uint8_t *ap = le ? field(data, len, AD_APPEARANCE, &an) : 0;
        const uint8_t *uu = le ? field(data, len, AD_UUID16_ALL, &un) : 0;
        if (le && !uu) uu = field(data, len, AD_UUID16_SOME, &un);
        for (k = 0; uu && k + 1 < un; k += 2) if (uu[k] == 0x12 && uu[k + 1] == 0x18) hid = 1;
        const unsigned code = le ? (ap && an >= 2 ? (unsigned)(ap[0] | ap[1] << 8) : 0u) : cod;
        memcpy(d->addr, addr, 6);
        d->le = (uint8_t)le; d->rssi = (int8_t)rssi;
        if (code || !d->code) d->code = code;
        if (le) {
            if (code == APPEARANCE_JOYSTICK || code == APPEARANCE_GAMEPAD || (hid && !code)) d->looks = NETMON_BT_CONTROLLER;
            else if (code >> 6 >= 0x21 && code >> 6 <= 0x25) d->looks = NETMON_BT_AUDIO;     /* the audio categories: sink, source, wearable... */
        } else {
            const unsigned major = cod >> 8 & 0x1Fu, minor = cod >> 2 & 0xFu;
            d->looks = major == COD_MAJOR_AUDIO ? NETMON_BT_AUDIO
                     : major == COD_MAJOR_PERIPHERAL && (minor == COD_MINOR_JOYSTICK || minor == COD_MINOR_GAMEPAD) ? NETMON_BT_CONTROLLER
                     : NETMON_BT_OTHER;
        }
        if (name[0]) { memset(d->name, 0, sizeof d->name); strncpy(d->name, name, sizeof d->name - 1); }
        if ((uint32_t)(s - s_seen) >= NETMON->bt_devices) NETMON->bt_devices = (uint32_t)(s - s_seen) + 1u;
    }
    if (le) {
        int an = 0, un = 0;
        const uint8_t *ap = field(data, len, AD_APPEARANCE, &an);
        const uint8_t *uu = field(data, len, AD_UUID16_ALL, &un);
        if (!uu) uu = field(data, len, AD_UUID16_SOME, &un);
        int hid = 0;
        for (k = 0; uu && k + 1 < un; k += 2) if (uu[k] == 0x12 && uu[k + 1] == 0x18) hid = 1;
        snprintf(extra, sizeof extra, "appearance %04x%s", ap && an >= 2 ? ap[0] | ap[1] << 8 : 0, hid ? " HID" : "");
    } else
        snprintf(extra, sizeof extra, "class %06x", cod);
    say("bt: %s %02x:%02x:%02x:%02x:%02x:%02x rssi %d %s \"%s\"", le ? "LE     " : "classic",
        addr[5], addr[4], addr[3], addr[2], addr[1], addr[0], rssi, extra, name);
}

/* ── THE LINK TO ONE DEVICE (classic). Connected, then paired: the chip does the pairing's
 * arithmetic (Secure Simple Pairing) and asks this side only what it is — a thing with no
 * screen and no keys, so nobody is asked to compare numbers — and for the link key of an
 * earlier pairing, which core 0 keeps on the card and hands back in the table. ── */
enum { OP_INQUIRY_CANCEL = 0x0402, OP_CREATE_CONNECTION = 0x0405, OP_DISCONNECT = 0x0406, OP_ACCEPT_CONNECTION = 0x0409,
       OP_LINK_KEY_REPLY = 0x040B, OP_LINK_KEY_NEGATIVE = 0x040C, OP_PIN_REPLY = 0x040D, OP_AUTH_REQUESTED = 0x0411,
       OP_SET_ENCRYPTION = 0x0413, OP_IO_CAPABILITY_REPLY = 0x042B, OP_USER_CONFIRM_REPLY = 0x042C,
       OP_WRITE_LOCAL_NAME = 0x0C13, OP_WRITE_SCAN_ENABLE = 0x0C1A, OP_WRITE_CLASS = 0x0C24, OP_WRITE_SSP_MODE = 0x0C56,
       EV_CONNECTION_COMPLETE = 0x03, EV_CONNECTION_REQUEST = 0x04, EV_DISCONNECTION_COMPLETE = 0x05, EV_AUTH_COMPLETE = 0x06,
       EV_ENCRYPTION_CHANGE = 0x08, EV_PIN_REQUEST = 0x16, EV_LINK_KEY_REQUEST = 0x17, EV_LINK_KEY_NOTIFICATION = 0x18,
       EV_IO_CAPABILITY_REQUEST = 0x31, EV_USER_CONFIRM_REQUEST = 0x33, EV_PAIRING_COMPLETE = 0x36,
       IO_NO_INPUT_NO_OUTPUT = 3, AUTH_GENERAL_BONDING = 4,
       LINK_DOWN = 0, LINK_CONNECTING, LINK_UP,
       ERR_KEY_MISSING = 0x06, ERR_AUTH_FAILURE = 0x05, REASON_USER_ENDED = 0x13,
       REASON_SUPERVISION_TIMEOUT = 0x08, REASON_LMP_TIMEOUT = 0x22,       /* (a link lost to distance, not ended) */
       OP_WRITE_PAGE_TIMEOUT = 0x0C18,
       /* A CALL LASTS 2.56 s (in slots of 0.625 ms), not the chip's 5.12: a device that is on
        * and listens the usual way (every 1.28 s) answers inside the first half; one that is
        * off holds the antenna, which the WiFi side shares, half as long */
       PAGE_SLOTS = 0x1000,
       PAGE_MS = 5000, PAIR_MS = 30000, RETRY_MS = 20000,
       /* calls to a device that does not answer, before waiting to be told again; and the
        * waits between them grow (x4 each). A speaker whose link we dropped without a word
        * (this monitor starts again whenever the WiFi side does: a network lost and joined
        * again) takes its own time to notice and listen for calls again: three calls in a
        * row all fell inside it (console, 2026-12-07). */
       TRIES = 4, WIFI_WAIT_MS = 25000, CALM_MS = 8000 };
/* TWO DEVICES AT ONCE, each with its link, its key and its channels: the audio device and
 * the controller. The audio side's code was written when there was one, and still says
 * s_link, s_key, s_chan. */
enum { LINK_AUDIO, LINK_PAD, LINKS };
static struct {
    volatile int state, auth, enc;      /* LINK_*; 0 pending, 1 done, -1 failed (each) */
    unsigned handle;
    uint8_t  addr[6];
    int      status;                    /* the HCI status of whatever failed */
} s_links[LINKS];
#define s_link s_links[LINK_AUDIO]
static struct { uint8_t addr[6], key[16]; int have, bad; } s_keys[LINKS];
#define s_key s_keys[LINK_AUDIO]
static int link_of_addr(const uint8_t *addr)
{
    for (int i = 0; i < LINKS; i++) if (!memcmp(addr, s_links[i].addr, 6)) return i;
    return -1;
}
static int link_of_handle(unsigned handle)
{
    for (int i = 0; i < LINKS; i++) if (s_links[i].state == LINK_UP && s_links[i].handle == handle) return i;
    return -1;
}
static volatile int s_inquiring;
/* a link that went down by itself, and why (the HCI reason): the main loop decides whether
 * to call it again; and the audio device's own call, accepted, waiting to be finished */
static volatile int s_lost[LINKS];
static volatile int s_audio_incoming;
static void audio_begin(const struct netmon_bt_choice *a);

/* ── L2CAP: channels over the link. Signalling on channel 1; ours start at 0x40. ── */
enum { CID_SIGNALLING = 1, CID_FIRST = 0x40, CHANNELS = 4, PSM_SDP = 1, PSM_AVDTP = 0x19, PSM_HID_CONTROL = 0x11, PSM_HID_INTERRUPT = 0x13, L2CAP_MTU = 1017,
       SIG_REJECT = 1, SIG_CONN_REQ, SIG_CONN_RSP, SIG_CONF_REQ, SIG_CONF_RSP, SIG_DISC_REQ, SIG_DISC_RSP, SIG_ECHO_REQ, SIG_ECHO_RSP,
       SIG_INFO_REQ, SIG_INFO_RSP, CONF_MTU = 1 };
static struct chan { volatile int open; int used, in_done, out_done; unsigned psm, remote, out_mtu; volatile int refused; } s_chans[LINKS][CHANNELS];
#define s_chan s_chans[LINK_AUDIO]
static unsigned s_sig_id;
static void put16(uint8_t *p, unsigned v);
#ifdef NETMON_LOCAL
/* ── HOW OFTEN THE CONTROLLER MAY SPEAK, HELD FROM HERE. It sends 285 reports a second, refuses
 * sniff mode, and this board's chip answers "done" to the quality of service asked for and goes
 * on as before (console, 2026-12-18): the sound got 43 of its 69 packets a second out. What HCI
 * has for a computer slower than its radio does it: the chip is told we have room for
 * HOST_PACKETS, and takes no more off the air until we say some are free. The audio device's
 * are freed at once; the controller's every PAD_EVERY_US, so it speaks a couple of times a
 * frame. A chip that refuses is left as it was. ── */
enum { OP_HOST_BUFFER_SIZE = 0x0C33, OP_SET_HOST_FLOW = 0x0C31, OP_HOST_COMPLETED = 0x0C35,
       HOST_PACKETS = 2, HOST_ACL_ONLY = 1, PAD_EVERY_US = 15000,
       HOST_LOST_US = 150000 };         /* nothing from a controller for this long: a packet of it was lost with a byte of the line, and its place with it */
static int s_host_flow, s_host_owed;
static uint32_t s_host_at, s_host_heard, s_host_lost;
static void host_free(unsigned handle, int n)
{
    uint8_t p[5] = { 1 };
    put16(p + 1, handle); put16(p + 3, (unsigned)n);
    send(OP_HOST_COMPLETED, p, 5);
}
static void host_took(unsigned handle)
{
    if (!s_host_flow) return;
    if (link_of_handle(handle) != LINK_PAD) { host_free(handle, 1); return; }
    s_host_owed++;
    s_host_heard = uvm2_now_us();
}
static void host_gives(void)
{
    if (!s_host_flow) return;
    if (s_links[LINK_PAD].state != LINK_UP) { s_host_owed = 0; s_host_at = s_host_heard = uvm2_now_us(); return; }
    const uint32_t now = uvm2_now_us();
    if (s_host_owed && (uint32_t)(now - s_host_at) >= PAD_EVERY_US) {
        const int n = s_host_owed;
        s_host_owed = 0; s_host_at = now;
        host_free(s_links[LINK_PAD].handle, n);
    } else if (!s_host_owed && (uint32_t)(now - s_host_heard) > HOST_LOST_US) {
        s_host_heard = now; s_host_lost++;
        host_free(s_links[LINK_PAD].handle, 1);
    }
}
#endif
static int s_credits_max = 1;
static uint32_t s_credit_at;            /* when the chip last said so */
static volatile int s_credits = 1;      /* ACL packets the chip has room for (it says when each has gone) */
static uint32_t s_acl_sent;
static void audio_heard(struct chan *c, const uint8_t *d, int n);
static uint8_t s_rx[1024];              /* the last packet on a channel of ours (AVDTP's answer) */
static volatile int s_rx_n;

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static unsigned get16(const uint8_t *p) { return (unsigned)(p[0] | p[1] << 8); }
static const char *hexs(const uint8_t *d, int n)
{
    static char text[200];
    int o = 0;
    for (int i = 0; i < n && o < (int)sizeof text - 4; i++) o += sprintf(text + o, "%02x", d[i]);
    text[o] = 0;
    return text;
}

/* (the first packets each way on the audio link go to the log: what a device that will not talk was told and said) */
enum { TRACE_PACKETS = 0 };             /* (70 while finding out why a headset would not talk: it fills the log) */
static int s_trace_left;
static int acl_send(int li, unsigned cid, const uint8_t *d, int n)
{
    uint8_t pkt[9 + L2CAP_MTU];
    if (s_links[li].state != LINK_UP || n > L2CAP_MTU) return 0;
    pkt[0] = H4_ACL;
    put16(pkt + 1, s_links[li].handle | 0x2000u);       /* the start of a packet */
    put16(pkt + 3, (unsigned)n + 4u);
    put16(pkt + 5, (unsigned)n);
    put16(pkt + 7, cid);
    memcpy(pkt + 9, d, (size_t)n);
    if (li == LINK_AUDIO && s_trace_left > 0) { s_trace_left--; say("bt: trace: out cid %04x, %d: %s", cid, n, hexs(d, n < 48 ? n : 48)); }
    if (s_credits > 0) s_credits--;
    s_acl_sent++;
    return tx(pkt, 9 + n);
}
static int l2cap_send(unsigned cid, const uint8_t *d, int n) { return acl_send(LINK_AUDIO, cid, d, n); }
static void sig(int li, int code, unsigned id, const uint8_t *d, int n)
{
    uint8_t m[64];
    m[0] = (uint8_t)code; m[1] = (uint8_t)id; put16(m + 2, (unsigned)n);
    if (n) memcpy(m + 4, d, (size_t)n);
    acl_send(li, CID_SIGNALLING, m, 4 + n);
}
static void chan_check(struct chan *c) { if (c->in_done && c->out_done) c->open = 1; }

static void on_signalling(int li, const uint8_t *d, int n)
{
    while (n >= 4) {
        const int code = d[0], id = d[1], len = (int)get16(d + 2);
        const uint8_t *p = d + 4;
        uint8_t r[16];
        if (4 + len > n) break;
        switch (code) {
        case SIG_CONN_REQ: {            /* the other side opening one to us: a controller's two, and anyone's question of what we are (sdp_request) */
            const unsigned psm = get16(p);
            struct chan *c = 0;
            if (psm == PSM_SDP || (li == LINK_PAD && (psm == PSM_HID_CONTROL || psm == PSM_HID_INTERRUPT)))
                for (int i = 0; i < CHANNELS && !c; i++) if (!s_chans[li][i].used) c = &s_chans[li][i];
            if (!c) {
                say("bt: l2cap: the device asks for psm %04x: refused", psm);
                put16(r, 0); put16(r + 2, get16(p + 2)); put16(r + 4, 2); put16(r + 6, 0);
                sig(li, SIG_CONN_RSP, (unsigned)id, r, 8);
                break;
            }
            memset(c, 0, sizeof *c);
            c->used = 1; c->psm = psm; c->out_mtu = 672; c->remote = get16(p + 2);
            put16(r, (unsigned)(CID_FIRST + (c - s_chans[li]))); put16(r + 2, c->remote); put16(r + 4, 0); put16(r + 6, 0);
            sig(li, SIG_CONN_RSP, (unsigned)id, r, 8);
            put16(r, c->remote); put16(r + 2, 0); r[4] = CONF_MTU; r[5] = 2; put16(r + 6, L2CAP_MTU);
            sig(li, SIG_CONF_REQ, ++s_sig_id, r, 8);
            break;
        }
        case SIG_CONN_RSP: {
            const unsigned local = get16(p + 2), result = get16(p + 4);
            if (local < CID_FIRST || local >= CID_FIRST + CHANNELS) break;
            struct chan *c = &s_chans[li][local - CID_FIRST];
            if (result == 1) break;                     /* pending: another follows */
            if (result != 0) { say("bt: l2cap: psm %04x refused (%u)", c->psm, result); c->refused = 1; break; }
            c->remote = get16(p);
            put16(r, c->remote); put16(r + 2, 0); r[4] = CONF_MTU; r[5] = 2; put16(r + 6, L2CAP_MTU);
            sig(li, SIG_CONF_REQ, ++s_sig_id, r, 8);
            break;
        }
        case SIG_CONF_REQ: {
            const unsigned local = get16(p);
            if (local < CID_FIRST || local >= CID_FIRST + CHANNELS) break;
            struct chan *c = &s_chans[li][local - CID_FIRST];
            for (int i = 4; i + 1 < len; i += 2 + p[i + 1])
                if ((p[i] & 0x7F) == CONF_MTU && p[i + 1] == 2) c->out_mtu = get16(p + i + 2);
            put16(r, c->remote); put16(r + 2, 0); put16(r + 4, 0);
            sig(li, SIG_CONF_RSP, (unsigned)id, r, 6);
            c->in_done = 1;
            chan_check(c);
            break;
        }
        case SIG_CONF_RSP: {
            const unsigned local = get16(p);
            if (local < CID_FIRST || local >= CID_FIRST + CHANNELS) break;
            struct chan *c = &s_chans[li][local - CID_FIRST];
            if (get16(p + 4) != 0) { say("bt: l2cap: configuration refused (%u)", get16(p + 4)); c->refused = 1; break; }
            c->out_done = 1;
            chan_check(c);
            break;
        }
        case SIG_DISC_REQ: {
            const unsigned local = get16(p);
            sig(li, SIG_DISC_RSP, (unsigned)id, p, 4);
            if (local >= CID_FIRST && local < CID_FIRST + CHANNELS) { s_chans[li][local - CID_FIRST].open = 0; s_chans[li][local - CID_FIRST].used = 0; }
            break;
        }
        case SIG_ECHO_REQ:
            sig(li, SIG_ECHO_RSP, (unsigned)id, 0, 0);
            break;
        case SIG_INFO_REQ: {            /* what this side can do beyond the basics: nothing */
            const unsigned type = get16(p);
            put16(r, type);
            if (type == 2) { put16(r + 2, 0); memset(r + 4, 0, 4); sig(li, SIG_INFO_RSP, (unsigned)id, r, 8); }
            else if (type == 3) { put16(r + 2, 0); memset(r + 4, 0, 8); r[4] = 0x02; sig(li, SIG_INFO_RSP, (unsigned)id, r, 12); }
            else { put16(r + 2, 1); sig(li, SIG_INFO_RSP, (unsigned)id, r, 4); }
            break;
        }
        case SIG_REJECT:
            say("bt: l2cap: the device rejected a command (%u)", get16(p));
            break;
        default:
            break;
        }
        d += 4 + len; n -= 4 + len;
    }
}

/* ACL data: an L2CAP packet may come in pieces (the first says how long the whole is). */
static void pad_report(const uint8_t *d, int n);
/* ── WHAT WE ARE, TO A DEVICE THAT ASKS (SDP). A speaker took our call without a question; a
 * headset (Jabra Evolve2 65, 2026-12-07) asked five times what services this side has, was
 * refused the channel each time, and never answered the request for its audio endpoints. So
 * there is one record, and it says: an audio source, A2DP 1.3, AVDTP 1.3 on L2CAP's 0x19.
 * It is given whole whatever attributes were asked for: 66 bytes, no continuation. ── */
enum { SDP_ERROR = 1, SDP_SEARCH = 2, SDP_SEARCH_RSP = 3, SDP_ATTR = 4, SDP_ATTR_RSP = 5, SDP_SEARCH_ATTR = 6, SDP_SEARCH_ATTR_RSP = 7,
       SDP_RECORD_HANDLE = 0x00010001, UUID_L2CAP = 0x0100, UUID_AVDTP = 0x0019, UUID_PUBLIC_BROWSE = 0x1002,
       UUID_AUDIO_SOURCE = 0x110A, UUID_A2DP = 0x110D };
/* The record, attribute by attribute (each value is one data element), in rising order of id. */
static const uint8_t SDP_A_HANDLE[]   = { 0x0A, 0x00, 0x01, 0x00, 0x01 };
static const uint8_t SDP_A_CLASS[]    = { 0x35, 3, 0x19, 0x11, 0x0A };                                  /* audio source */
static const uint8_t SDP_A_PROTOCOL[] = { 0x35, 16, 0x35, 6, 0x19, 0x01, 0x00, 0x09, 0x00, 0x19,       /* over L2CAP psm 0x19... */
                                                    0x35, 6, 0x19, 0x00, 0x19, 0x09, 0x01, 0x03 };     /* ...speaking AVDTP 1.3 */
static const uint8_t SDP_A_BROWSE[]   = { 0x35, 3, 0x19, 0x10, 0x02 };                                  /* in the public group */
static const uint8_t SDP_A_PROFILE[]  = { 0x35, 8, 0x35, 6, 0x19, 0x11, 0x0D, 0x09, 0x01, 0x03 };      /* A2DP 1.3 */
static const uint8_t SDP_A_FEATURES[] = { 0x09, 0x00, 0x01 };                                           /* a player */
static const struct { unsigned id; const uint8_t *v; int n; } SDP_ATTRS[] = {
    { 0x0000, SDP_A_HANDLE, sizeof SDP_A_HANDLE }, { 0x0001, SDP_A_CLASS, sizeof SDP_A_CLASS }, { 0x0004, SDP_A_PROTOCOL, sizeof SDP_A_PROTOCOL },
    { 0x0005, SDP_A_BROWSE, sizeof SDP_A_BROWSE }, { 0x0009, SDP_A_PROFILE, sizeof SDP_A_PROFILE }, { 0x0311, SDP_A_FEATURES, sizeof SDP_A_FEATURES },
};
static int sdp_ours(unsigned uuid)
{
    return uuid == UUID_L2CAP || uuid == UUID_AVDTP || uuid == UUID_PUBLIC_BROWSE || uuid == UUID_AUDIO_SOURCE || uuid == UUID_A2DP;
}
/* A data element sequence's header: where its body starts and ends. */
static int sdp_seq(const uint8_t *d, int n, int *at, int *end)
{
    if (n >= 2 && d[0] == 0x35) { *at = 2; *end = 2 + d[1]; }
    else if (n >= 3 && d[0] == 0x36) { *at = 3; *end = 3 + (d[1] << 8 | d[2]); }
    else return 0;
    return *end <= n;
}
/* Does the record answer this search (a sequence of UUIDs, all of which it must hold)? `*used`: the bytes the pattern took. */
static int sdp_match(const uint8_t *d, int n, int *used)
{
    int at, end, all = 1, any = 0;
    if (!sdp_seq(d, n, &at, &end)) return -1;
    while (at < end) {
        unsigned uuid;
        if (d[at] == 0x19 && at + 3 <= end) { uuid = (unsigned)(d[at + 1] << 8 | d[at + 2]); at += 3; }
        else if (d[at] == 0x1A && at + 5 <= end) { uuid = (unsigned)(d[at + 3] << 8 | d[at + 4]); if (d[at + 1] | d[at + 2]) uuid = 0xFFFFFFFFu; at += 5; }
        else if (d[at] == 0x1C && at + 17 <= end) { uuid = (unsigned)(d[at + 3] << 8 | d[at + 4]); if (d[at + 1] | d[at + 2]) uuid = 0xFFFFFFFFu; at += 17; }
        else return -1;
        any = 1;
        if (!sdp_ours(uuid)) all = 0;
    }
    *used = end;
    return any && all;
}
/* The record's attributes that a list of ids and ranges asks for, as one sequence. `*used`: the bytes the list took. */
static int sdp_attributes(const uint8_t *d, int n, uint8_t *out, int *used)
{
    int at, end, k = 2;
    if (!sdp_seq(d, n, &at, &end)) return -1;
    for (unsigned i = 0; i < sizeof SDP_ATTRS / sizeof SDP_ATTRS[0]; i++) {
        int wanted = 0;
        for (int a = at; a < end && !wanted; ) {
            if (d[a] == 0x09 && a + 3 <= end) { wanted = (unsigned)(d[a + 1] << 8 | d[a + 2]) == SDP_ATTRS[i].id; a += 3; }
            else if (d[a] == 0x0A && a + 5 <= end) { wanted = SDP_ATTRS[i].id >= (unsigned)(d[a + 1] << 8 | d[a + 2]) && SDP_ATTRS[i].id <= (unsigned)(d[a + 3] << 8 | d[a + 4]); a += 5; }
            else return -1;
        }
        if (!wanted) continue;
        out[k++] = 0x09; out[k++] = (uint8_t)(SDP_ATTRS[i].id >> 8); out[k++] = (uint8_t)SDP_ATTRS[i].id;
        memcpy(out + k, SDP_ATTRS[i].v, (size_t)SDP_ATTRS[i].n); k += SDP_ATTRS[i].n;
    }
    out[0] = 0x35; out[1] = (uint8_t)(k - 2);
    *used = end;
    return k;
}
/* AN ANSWER NO LONGER THAN THE ASKER TAKES. The headset's channel takes 48 bytes and it asked
 * for 32 at most of one attribute: the whole record, 76 bytes, was sent anyway, it never got
 * (or never took) an answer to its question, and went no further (the trace, 2026-12-07).
 * So only what was asked for is given, and what does not fit goes in pieces: the answer ends
 * with where the next piece starts, and the asker asks again with that. */
static void sdp_request(int li, struct chan *c, const uint8_t *d, int n)
{
    uint8_t m[160], body[96];
    int k = 5, used = 0, used2 = 0, len = -1, at = 5, max = 0;
    if (n < 5) return;
    m[1] = d[1]; m[2] = d[2];                           /* (the transaction's number) */
    if (d[0] == SDP_SEARCH_ATTR) {
        const int match = sdp_match(d + at, n - at, &used);
        if (match >= 0 && at + used + 2 <= n) {
            at += used; max = d[at] << 8 | d[at + 1]; at += 2;
            const int a = sdp_attributes(d + at, n - at, body + 2, &used2);
            if (a >= 0) {
                at += used2;
                if (match) { body[0] = 0x35; body[1] = (uint8_t)a; len = a + 2; }
                else { body[0] = 0x35; body[1] = 0; len = 2; }
            }
        }
    } else if (d[0] == SDP_ATTR && n >= at + 6 && (uint32_t)((uint32_t)d[5] << 24 | d[6] << 16 | d[7] << 8 | d[8]) == SDP_RECORD_HANDLE) {
        max = d[9] << 8 | d[10]; at = 11;
        len = sdp_attributes(d + at, n - at, body, &used2);
        at += used2;
    } else if (d[0] == SDP_SEARCH) {
        const int match = sdp_match(d + at, n - at, &used);
        if (match >= 0) {
            m[0] = SDP_SEARCH_RSP;
            m[k++] = 0; m[k++] = (uint8_t)match; m[k++] = 0; m[k++] = (uint8_t)match;
            if (match) { m[k++] = (uint8_t)(SDP_RECORD_HANDLE >> 24); m[k++] = (uint8_t)(SDP_RECORD_HANDLE >> 16); m[k++] = (uint8_t)(SDP_RECORD_HANDLE >> 8); m[k++] = (uint8_t)SDP_RECORD_HANDLE; }
            m[k++] = 0;
            len = -2;
        }
    }
    if (len >= 0) {                                     /* a piece of `body`, from where the asker's continuation says */
        int from = 0;
        if (at < n && d[at] == 2 && at + 3 <= n) from = d[at + 1] << 8 | d[at + 2];
        if (from > len) from = len;
        int piece = len - from;
        const int room = (int)c->out_mtu - 5 - 2 - 3;
        if (max >= 7 && piece > max) piece = max;
        if (room > 0 && piece > room) piece = room;
        m[0] = d[0] == SDP_ATTR ? SDP_ATTR_RSP : SDP_SEARCH_ATTR_RSP;
        m[k++] = (uint8_t)(piece >> 8); m[k++] = (uint8_t)piece;
        memcpy(m + k, body + from, (size_t)piece); k += piece;
        if (from + piece < len) { m[k++] = 2; m[k++] = (uint8_t)((from + piece) >> 8); m[k++] = (uint8_t)(from + piece); }
        else m[k++] = 0;
    } else if (len == -1) {
        m[0] = SDP_ERROR; m[k++] = 0; m[k++] = d[0] == SDP_ATTR ? 2 : 3;       /* no such record / not understood */
    }
    m[3] = (uint8_t)((k - 5) >> 8); m[4] = (uint8_t)(k - 5);
    say("bt: sdp: asked %s -> %d bytes of answer%s", hexs(d, n < 40 ? n : 40), k, m[0] == SDP_ERROR ? " (not understood)" : "");
    acl_send(li, c->remote, m, k);
}

/* A packet of the audio profile's signalling that no one is waiting for (avdtp() below waits for
 * the answers to its own commands): a command of the device's, or the answer to our restart,
 * which goes out under a label avdtp() does not use. */
enum { AVDTP_OUR_RESTART = 0xF0 };
static int avdtp_unasked(const uint8_t *d) { return (d[0] & 3) == 0 || (d[0] & 0xF0) == AVDTP_OUR_RESTART; }

static void on_acl(unsigned handle_flags, const uint8_t *d, int n)
{
    static uint8_t wholes[LINKS][2048];
    static int haves[LINKS], needs[LINKS];
    const unsigned pb = handle_flags >> 12 & 3u;
    const int li = link_of_handle(handle_flags & 0x0FFFu);
    if (li < 0) return;
    uint8_t *whole = wholes[li];
    int have = haves[li], need = needs[li];
    if (pb != 1) {                                      /* a start */
        if (n < 4) return;
        have = 0;
        need = (int)get16(d) + 4;
    }
    if (have + n > (int)sizeof wholes[0]) { haves[li] = needs[li] = 0; return; }
    memcpy(whole + have, d, (size_t)n);
    have += n;
    haves[li] = have; needs[li] = need;
    if (!need || have < need) return;
    const unsigned cid = get16(whole + 2);
    const int len = need - 4;
    haves[li] = needs[li] = 0;
    if (li == LINK_AUDIO && s_trace_left > 0) { s_trace_left--; say("bt: trace: in  cid %04x, %d: %s", cid, len, hexs(whole + 4, len < 48 ? len : 48)); }
    if (cid == CID_SIGNALLING) on_signalling(li, whole + 4, len);
    else if (cid < CID_FIRST || cid >= CID_FIRST + CHANNELS) return;
    else if (s_chans[li][cid - CID_FIRST].psm == PSM_SDP) sdp_request(li, &s_chans[li][cid - CID_FIRST], whole + 4, len);
    else if (li == LINK_PAD) {
        if (s_chans[li][cid - CID_FIRST].psm == PSM_HID_INTERRUPT) pad_report(whole + 4, len);
    } else if (s_chans[li][cid - CID_FIRST].psm == PSM_AVDTP && len >= 2 && avdtp_unasked(whole + 4)) {
        audio_heard(&s_chans[li][cid - CID_FIRST], whole + 4, len);
    } else if (len <= (int)sizeof s_rx) {
        memcpy(s_rx, whole + 4, (size_t)len);
        s_rx_n = len;
    }
}

static struct chan *l2cap_open_on(int li, unsigned psm);
static struct chan *l2cap_open(unsigned psm) { return l2cap_open_on(LINK_AUDIO, psm); }
static struct chan *l2cap_open_on(int li, unsigned psm)
{
    uint8_t r[4];
    for (int i = 0; i < CHANNELS; i++) {
        struct chan *c = &s_chans[li][i];
        if (c->used) continue;
        memset(c, 0, sizeof *c);
        c->used = 1; c->psm = psm; c->out_mtu = 672;    /* (L2CAP's default, until the device says) */
        put16(r, psm); put16(r + 2, (unsigned)(CID_FIRST + i));
        sig(li, SIG_CONN_REQ, ++s_sig_id, r, 4);
        const uint32_t t0 = uvm2_now_us();
        while (!c->open && !c->refused && s_links[li].state == LINK_UP && (uint32_t)(uvm2_now_us() - t0) < 5000000u) pump(20);
        if (c->open) return c;
        c->used = 0;
        return 0;
    }
    return 0;
}

/* ── AVDTP, the audio profile's signalling: a command on its channel, and the answer. The
 * count of the answer's bytes after its two of header, or -1 (no answer, or a refusal). ── */
enum { AVDTP_DISCOVER = 1, AVDTP_GET_CAPABILITIES = 2, AVDTP_SET_CONFIGURATION = 3, AVDTP_OPEN = 6, AVDTP_START = 7, AVDTP_SUSPEND = 9, AVDTP_ACCEPT = 2,
       CAP_MEDIA_TRANSPORT = 1, CAP_MEDIA_CODEC = 7, CAP_CONTENT_PROTECTION = 4, CP_SCMS_T = 2,
       SBC_CAP_44100 = 0x20, SBC_CAP_STEREO = 0x02, SBC_CAP_16_BLOCKS = 0x10, SBC_CAP_8_SUBBANDS = 0x04, SBC_CAP_LOUDNESS = 0x01,
       OUR_SEID = 1,
       SOUND_CHANNELS = 2,              /* always two sides: a headset played nothing of one channel's worth, and games have two */
       BITPOOL = 35,                    /* SBC's "stereo" mode at its middle quality: 82 bytes a frame, 226 kbit/s */
#ifdef NETMON_LOCAL
       /* THE MOST, as many as the device's channel takes: 7 are 588 bytes, still one packet on
        * the air (a 2-DH5 takes 679), and 49 a second instead of 69. The first Zero's chip got
        * 43 a second out beside a controller (console, 2026-12-18). */
       FRAMES_PER_PACKET = 7,           /* 896 samples, 20.3 ms */
#else
       FRAMES_PER_PACKET = 5,           /* 640 samples, 14.5 ms */
#endif
       SOUND_HEADER = 14,               /* RTP's twelve bytes, the copy protection's, SBC's own */
       DISCOVER_TRIES = 4 };
static int avdtp(struct chan *c, int signal, const uint8_t *params, int n, uint8_t *out, int max)
{
    static unsigned label;
    uint8_t m[32];
    if (++label % 16u == AVDTP_OUR_RESTART >> 4) label++;
    m[0] = (uint8_t)(label << 4); m[1] = (uint8_t)signal;
    if (n) memcpy(m + 2, params, (size_t)n);
    s_rx_n = 0;
    l2cap_send(c->remote, m, 2 + n);
    if (!wait_change(&s_rx_n, 0, 3000)) return -1;
    if (s_rx_n < 2 || (s_rx[0] & 3) != AVDTP_ACCEPT || (s_rx[1] & 0x3F) != signal) {
        say("bt: avdtp: signal %d answered %s", signal, hexs(s_rx, s_rx_n));
        return -1;
    }
    const int k = s_rx_n - 2 < max ? s_rx_n - 2 : max;
    memcpy(out, s_rx + 2, (size_t)k);
    return k;
}

/* ── THE SOUND, once the device has agreed a format: SBC frames in RTP packets on the
 * second channel. Its samples come from the table's ring (core 0 writes them), and for the
 * first moments after connecting from a few notes made here, so that a connection is
 * heard. When there is nothing to play, silence is sent (audio_service says why). ── */
static struct { int on, playing; struct chan *media; struct sbc sbc; unsigned seq; uint32_t stamp, packets, skipped, underruns, tone_left, tone_at; uint32_t due_us;
                uint32_t waited; int protect, silent, frames;          /* (frames: how many go in a packet) */
                int suspended; unsigned signal_to; uint8_t seid; uint32_t restart_us;       /* (audio_heard) */
                uint32_t frac; } s_audio;      /* (frac: where between two of the game's samples the next of ours falls, Q16) */
/* THE PACKETS MADE AND NOT YET TAKEN BY THE CHIP. The sound is taken from the game's ring and
 * encoded on time whatever the radio does; the chip is given them as it has room. It used to wait
 * up to 60 ms for room and then drop the packet: with WiFi and Bluetooth on one radio the chip
 * went without room for longer five times a second, each a 14.5 ms hole (console, 2026-12-10:
 * 47 dropped in 10 s, "the sound cuts all the time"). A speaker holds far more than this queue
 * in hand, so a burst after a wait plays whole. Full, the oldest goes (skipped). */
enum { AQ_N = 32, AQ_BYTES = 14 + FRAMES_PER_PACKET * 96 };    /* 32 packets: 464 ms */
static struct { uint8_t d[AQ_N][AQ_BYTES]; uint16_t n[AQ_N]; uint32_t head, tail, peak; } s_aq;
static void audio_port(int on)
{
    struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    p->r = p->w;                                        /* from now: nothing older is played */
    p->magic = UVM2_PITREX_SOUND_MAGIC;
    p->on = (uint32_t)on;
}

/* A CHIME, enough to say "connected": jingle.c (tools/gen_jingle.py, from ElevenLabs; it
 * replaced four rising triangle notes, 2026-12-08). Its samples are at
 * jingle_hz, a half or less of ours: straight lines between them. */
extern const uint32_t jingle_hz, jingle_n;
extern const int16_t jingle[];
static void tone(int16_t *out, int n)
{
    const uint32_t step = (uint32_t)(((uint64_t)jingle_hz << 16) / NETMON_PCM_HZ);
    for (int i = 0; i < n; i++, s_audio.tone_at++) {
        const uint32_t q = (uint32_t)(((uint64_t)s_audio.tone_at * step));
        const uint32_t k = q >> 16, f = q & 0xFFFFu;
        if (k + 1 >= jingle_n) { out[i] = 0; continue; }
        out[i] = (int16_t)(jingle[k] + (((int32_t)jingle[k + 1] - jingle[k]) * (int32_t)f >> 16));
    }
}

/* THE DEVICE STOPS THE STREAM AND STARTS IT AGAIN: a speaker may suspend it (a silence is a
 * reason to), and then plays nothing it is sent until it is started again. Its word was read as
 * nothing and the sound went on being sent to a speaker that was not listening. Now it is
 * answered, nothing is sent meanwhile, and when there is sound to play we start the stream
 * (restart, from audio_service). */
static void audio_heard(struct chan *c, const uint8_t *d, int n)
{
    const int signal = d[1] & 0x3F;
    if ((d[0] & 3) != 0) {                              /* the answer to our restart */
        say("bt: avdtp: our restart answered %s", hexs(d, n < 24 ? n : 24));
        if (signal == AVDTP_START && (d[0] & 3) == AVDTP_ACCEPT) { s_audio.suspended = 0; s_audio.due_us = uvm2_now_us(); }
        return;
    }
    say("bt: avdtp: the device says %s", hexs(d, n < 24 ? n : 24));
    if (!s_audio.on || (signal != AVDTP_SUSPEND && signal != AVDTP_START)) return;
    const uint8_t yes[2] = { (uint8_t)((d[0] & 0xF0) | AVDTP_ACCEPT), (uint8_t)signal };
    l2cap_send(c->remote, yes, 2);
    s_audio.suspended = signal == AVDTP_SUSPEND;
    s_audio.due_us = uvm2_now_us();
    s_audio.restart_us = 0;
}
static void restart(void)
{
    enum { AGAIN_US = 1000000 };
    const uint32_t now = uvm2_now_us();
    if (s_audio.restart_us && (uint32_t)(now - s_audio.restart_us) < AGAIN_US) return;
    const uint8_t m[3] = { AVDTP_OUR_RESTART, AVDTP_START, s_audio.seid };
    l2cap_send(s_audio.signal_to, m, 3);
    s_audio.restart_us = now | 1u;
}

static void audio_service(void)
{
#ifdef NETMON_LOCAL
    /* the chip's word that packets had gone, lost with a byte of the line: without it no more
     * would ever be sent. It holds them 20 ms, not a second. */
    enum { CREDITS_LOST_US = 1000000 };
    if (s_credits <= 0 && (uint32_t)(uvm2_now_us() - s_credit_at) > CREDITS_LOST_US) {
        s_credits = s_credits_max;
        s_credit_at = uvm2_now_us();
        say("bt: no word from the chip for a second: sending again");
    }
#endif
    const int SAMPLES = s_audio.frames * SBC_SAMPLES;
    static int16_t pcm[FRAMES_PER_PACKET * SBC_SAMPLES * SOUND_CHANNELS];       /* left, right, left... */
    uint8_t pkt[14 + FRAMES_PER_PACKET * 96];
    struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    if (!s_audio.on || s_link.state != LINK_UP) return;
    p->beat++;
    if (s_audio.suspended) {
        if (p->w != p->r || s_audio.tone_left) restart();
        return;
    }
    {   /* A SECOND WITH A LOSS, SAID: when the queue filled (the chip took nothing for ~460 ms) or
         * the game had nothing ready, the line says when, how deep the queue went and what the
         * chip had room for; quiet seconds say nothing */
        static uint32_t said_us, skipped0, under0, peak_s;
        const uint32_t now = uvm2_now_us(), q = s_aq.head - s_aq.tail;
        if (q > peak_s) peak_s = q;
        if (now - said_us >= 1000000u) {
            if (s_audio.skipped != skipped0 || s_audio.underruns != under0)
                say("bt: sound: lost %lu packets, the game dry %lu times this second; queue peak %lu of %d, chip room %d",
                    (unsigned long)(s_audio.skipped - skipped0), (unsigned long)(s_audio.underruns - under0),
                    (unsigned long)peak_s, AQ_N, (int)s_credits);
            skipped0 = s_audio.skipped; under0 = s_audio.underruns; peak_s = 0; said_us = now;
        }
    }
    for (int round = 0; round < 4; round++) {
        /* the queue to the chip, as far as it has room */
        while (s_aq.tail != s_aq.head && s_credits > 0) {
            const uint32_t k = s_aq.tail % AQ_N;
            l2cap_send(s_audio.media->remote, s_aq.d[k], s_aq.n[k]);
            s_aq.tail++;
            s_audio.packets++;
        }
        if (s_aq.tail != s_aq.head) s_audio.waited++;
        /* REAL TIME IS KEPT HERE: a packet each time its samples' worth of time has gone. The
         * game writes ahead of what has been taken, so taking faster would only make it
         * write faster. */
        if (s_audio.playing && (int32_t)(uvm2_now_us() - s_audio.due_us) < 0) return;
#ifdef NETMON_LOCAL
        /* NOBODY CALLED FOR A WHILE (one program gave way to another): the time that went by is
         * not made up for, or its silence would all be sent at once and stand as delay */
        enum { GAP_US = 200000 };
        if (s_audio.playing && (int32_t)(uvm2_now_us() - s_audio.due_us) > GAP_US) s_audio.due_us = uvm2_now_us();
#endif
        if (s_audio.tone_left) {
            tone(pcm, SAMPLES);
            for (int i = SAMPLES - 1; i >= 0; i--) pcm[2 * i] = pcm[2 * i + 1] = pcm[i];      /* (the same in both ears) */
            s_audio.tone_left = s_audio.tone_left > SAMPLES ? s_audio.tone_left - SAMPLES : 0;
            p->r = p->w;                                /* (what was written meanwhile is not played late) */
        } else {
            /* the game's samples, at its rate, brought to ours: straight lines between them */
            const uint32_t hz = p->hz ? p->hz : NETMON_PCM_HZ, step = (uint32_t)(((uint64_t)hz << 16) / NETMON_PCM_HZ);
            const uint32_t two = p->channels == 2, per = two ? 2u : 1u;        /* (the entries of the ring a sample takes) */
            const uint32_t w = p->w;
            uint32_t r = p->r;
            if (w - r > UVM2_PITREX_SOUND_RING) { r = w - UVM2_PITREX_SOUND_RING; s_audio.frac = 0; }     /* the writer lapped: the oldest are gone */
            const uint32_t need = ((uint32_t)(((uint64_t)SAMPLES * step + s_audio.frac) >> 16) + 2u) * per;
            /* NOTHING TO PLAY: SILENCE IS SENT. A speaker or a headset that hears nothing for a
             * while takes it that it is not wanted and goes (seen 2026-12-07: "it
             * disconnects, and soon"); one that is being sent silence stays for ever. */
            const int silent = w - r < need;
            if (silent) {
                if (!s_audio.silent) { s_audio.silent = 1; s_audio.underruns++; }
                memset(pcm, 0, sizeof pcm);
                s_audio.frac = 0;
            } else s_audio.silent = 0;
            uint32_t frac = s_audio.frac;
            for (int i = 0; i < SAMPLES && !silent; i++) {
                for (uint32_t ch = 0; ch < SOUND_CHANNELS; ch++) {
                    const uint32_t side = two ? ch : 0u;
                    const int32_t a = p->pcm[(r + side) & (UVM2_PITREX_SOUND_RING - 1u)], b = p->pcm[(r + per + side) & (UVM2_PITREX_SOUND_RING - 1u)];
                    pcm[i * SOUND_CHANNELS + ch] = (int16_t)(a + (((b - a) * (int32_t)(frac >> 4)) >> 12));
                }
                frac += step;
                r += (frac >> 16) * per;
                frac &= 0xFFFFu;
            }
            s_audio.frac = frac;
            p->r = r;
        }
        if (!s_audio.playing) { s_audio.playing = 1; s_audio.due_us = uvm2_now_us(); }
        s_audio.due_us += (uint32_t)((uint64_t)SAMPLES * 1000000u / NETMON_PCM_HZ);
        pkt[0] = 0x80; pkt[1] = 0x60;                   /* RTP, version 2; a payload type of the dynamic range */
        pkt[2] = (uint8_t)(s_audio.seq >> 8); pkt[3] = (uint8_t)s_audio.seq;
        pkt[4] = (uint8_t)(s_audio.stamp >> 24); pkt[5] = (uint8_t)(s_audio.stamp >> 16); pkt[6] = (uint8_t)(s_audio.stamp >> 8); pkt[7] = (uint8_t)s_audio.stamp;
        memset(pkt + 8, 0, 4);
        int at = 12;
        if (s_audio.protect) pkt[at++] = 0;             /* SCMS-T's byte: copying allowed */
        pkt[at++] = (uint8_t)s_audio.frames;                  /* SBC's own byte: how many frames follow */
        for (int f = 0; f < s_audio.frames; f++) at += sbc_encode(&s_audio.sbc, pcm + f * SBC_SAMPLES * SOUND_CHANNELS, pkt + at);
        if (s_aq.head - s_aq.tail >= AQ_N) { s_aq.tail++; s_audio.skipped++; }   /* full: the oldest goes */
        {
            const uint32_t k = s_aq.head % AQ_N;
            memcpy(s_aq.d[k], pkt, (size_t)at);
            s_aq.n[k] = (uint16_t)at;
            s_aq.head++;
            if (s_aq.head - s_aq.tail > s_aq.peak) s_aq.peak = s_aq.head - s_aq.tail;
        }
        s_audio.seq++;
        s_audio.stamp += SAMPLES;
    }
    while (s_aq.tail != s_aq.head && s_credits > 0) {
        const uint32_t k = s_aq.tail % AQ_N;
        l2cap_send(s_audio.media->remote, s_aq.d[k], s_aq.n[k]);
        s_aq.tail++;
        s_audio.packets++;
    }
}

static void sound_while_waiting(void)
{
    static int inside;
    if (!s_audio.on || inside) return;
    inside = 1;
    audio_service();
    inside = 0;
}

/* ── THE CONTROLLER: a classic HID device. Two channels, control and interrupt; on the
 * second it sends a report whenever something on it changes (and many times a second
 * regardless). Either side may open them: we do after calling it (the first time, with it
 * in its pairing mode), it does after calling us (every time it is switched on later).
 *
 * THE REPORTS UNDERSTOOD ARE SONY'S, which is what the controller on the bench says it is
 * ("DualSense Wireless Controller"): 0x01, the short one every such controller starts with —
 * sticks, then the d-pad as a direction in the low half of a byte with the four face
 * buttons above it, then the shoulders and the rest — and 0x31, the long one it changes to
 * once asked for its features. Anything else is logged, three times, and ignored. ── */
enum { HID_INPUT = 0xA1, REPORT_SHORT = 0x01, REPORT_LONG = 0x31,
       /* THE RADIO IS ONE, AND THE SOUND NEEDS MOST OF IT. A controller that calls us leads
        * its link, and the chip then lives in two networks at once, hopping between ours
        * (the speaker's) and the controller's: the sound got 27 of its 70 packets a second
        * out and went in jerks (console, 2026-12-07). So we ask to lead that link too
        * (OP_SWITCH_ROLE), and then tell the controller to speak only every SNIFF_SLOTS
        * (sniff mode: a slot is 0.625 ms) — its reports need not come faster than a frame. */
       OP_SNIFF_MODE = 0x0803, OP_SWITCH_ROLE = 0x080B, OP_WRITE_DEFAULT_POLICY = 0x080F, POLICY_ROLE_SWITCH = 1, POLICY_SNIFF = 4,
       EV_MODE_CHANGE = 0x14, EV_ROLE_CHANGE = 0x12, ROLE_MASTER = 0,
       SNIFF_SLOTS = 24, SNIFF_ATTEMPT = 2, SNIFF_TIMEOUT = 1,
       /* ...WHICH THIS CONTROLLER REFUSES (status 24: not allowed), and goes on at three
        * hundred reports a second, with the sound losing 1 to 7 packets a second to it. Two
        * more things, then, both the chip's to do as the link's leader: it is told how often
        * the controller needs to be heard (HCI QoS Setup: a latency, which is how often the
        * leader lets it speak), and the audio link is given the chip's high priority (its
        * maker's command, the one Android uses while music plays). */
       OP_QOS_SETUP = 0x0807, EV_QOS_SETUP_COMPLETE = 0x0D, QOS_BEST_EFFORT = 1, PAD_LATENCY_US = 16000,
       OP_BRCM_ACL_PRIORITY = 0xFC57, ACL_PRIORITY_HIGH = 1 };
static volatile int s_pad_qos = -1;
static volatile int s_pad_role = -1, s_pad_mode = -1;
/* A CONTROLLER NOBODY TOUCHES IS LET GO after PAD_IDLE_MS, so that it switches itself off and
 * keeps its battery (pressing its button brings it back: it calls us). Touching is a
 * button changing or a stick moving by more than PAD_MOVED. An audio device is never let go. */
enum { PAD_IDLE_MS = 10 * 60 * 1000, PAD_MOVED = 24 };
static struct { int incoming, ready; uint32_t reports, unknown; uint32_t touched_us; uint32_t buttons; int8_t at[4]; } s_pad;
/* why each link last went down, kept apart from the log (which fills): [link][0] counts, [link][1..] the last reasons */
volatile uint8_t bt_downs[LINKS][8];
static void pad_port(int on)
{
    struct uvm2_pitrex_pad *p = UVM2_PITREX_PAD;
    p->buttons = 0; p->lx = p->ly = p->rx = p->ry = 0; p->l2 = p->r2 = 0;
    p->magic = UVM2_PITREX_PAD_MAGIC;
    p->on = (uint32_t)on;
}
static void pad_begin(const struct netmon_bt_choice *c)
{
    memset(&s_links[LINK_PAD], 0, sizeof s_links[LINK_PAD]);
    memset(s_chans[LINK_PAD], 0, sizeof s_chans[LINK_PAD]);
    memset(&s_pad, 0, sizeof s_pad);
    s_pad_role = s_pad_mode = -1;
    memcpy(s_links[LINK_PAD].addr, c->addr, 6);
    if (memcmp(s_keys[LINK_PAD].addr, c->addr, 6)) memset(&s_keys[LINK_PAD], 0, sizeof s_keys[LINK_PAD]);
    if (!s_keys[LINK_PAD].have && c->has_key) { memcpy(s_keys[LINK_PAD].addr, c->addr, 6); memcpy(s_keys[LINK_PAD].key, c->key, 16); s_keys[LINK_PAD].have = 1; }
    s_links[LINK_PAD].state = LINK_CONNECTING;
}
static void pad_report(const uint8_t *d, int n)
{
    static const uint8_t hat[8] = { UVM2_PAD_UP, UVM2_PAD_UP | UVM2_PAD_RIGHT, UVM2_PAD_RIGHT, UVM2_PAD_RIGHT | UVM2_PAD_DOWN, UVM2_PAD_DOWN,
                                    UVM2_PAD_DOWN | UVM2_PAD_LEFT, UVM2_PAD_LEFT, UVM2_PAD_LEFT | UVM2_PAD_UP };
    struct uvm2_pitrex_pad *p = UVM2_PITREX_PAD;
    const uint8_t *st, *b;                              /* the four stick bytes; the three of buttons */
    uint8_t l2, r2;
    if (n >= 11 && d[0] == HID_INPUT && d[1] == REPORT_SHORT) { st = d + 2; b = d + 6; l2 = d[9]; r2 = d[10]; }
    else if (n >= 13 && d[0] == HID_INPUT && d[1] == REPORT_LONG) { st = d + 3; l2 = d[7]; r2 = d[8]; b = d + 10; }
    else {
        if (s_pad.unknown++ < 3) say("bt: controller: a report not understood, %d bytes: %s", n, hexs(d, n > 24 ? 24 : n));
        return;
    }
    uint32_t held = (b[0] & 15) < 8 ? hat[b[0] & 15] : 0;
    if (b[0] & 0x10) held |= UVM2_PAD_WEST;
    if (b[0] & 0x20) held |= UVM2_PAD_SOUTH;
    if (b[0] & 0x40) held |= UVM2_PAD_EAST;
    if (b[0] & 0x80) held |= UVM2_PAD_NORTH;
    if (b[1] & 0x01) held |= UVM2_PAD_L1;
    if (b[1] & 0x02) held |= UVM2_PAD_R1;
    if (b[1] & 0x04) held |= UVM2_PAD_L2;
    if (b[1] & 0x08) held |= UVM2_PAD_R2;
    if (b[1] & 0x10) held |= UVM2_PAD_SELECT;
    if (b[1] & 0x20) held |= UVM2_PAD_START;
    if (b[1] & 0x40) held |= UVM2_PAD_L3;
    if (b[1] & 0x80) held |= UVM2_PAD_R3;
    if (b[2] & 0x01) held |= UVM2_PAD_HOME;
    if (s_pad.reports < 2 || held != p->buttons) {
        if (s_pad.reports < 40) say("bt: controller: report %02x, %d bytes: buttons %05lx sticks %d %d %d %d: %s", d[1], n, (unsigned long)held,
                                    st[0] - 128, st[1] - 128, st[2] - 128, st[3] - 128, hexs(d, n > 14 ? 14 : n));
    }
    {   int moved = held != s_pad.buttons || s_pad.reports == 0;
        for (int i = 0; i < 4; i++) { const int dlt = (int8_t)(st[i] - 128) - s_pad.at[i]; if (dlt > PAD_MOVED || dlt < -PAD_MOVED) moved = 1; }
        if (moved) { s_pad.touched_us = uvm2_now_us(); s_pad.buttons = held; for (int i = 0; i < 4; i++) s_pad.at[i] = (int8_t)(st[i] - 128); }
    }
    s_pad.reports++;
    p->lx = (int8_t)(st[0] - 128); p->ly = (int8_t)(st[1] - 128); p->rx = (int8_t)(st[2] - 128); p->ry = (int8_t)(st[3] - 128);
    p->l2 = l2; p->r2 = r2;
    p->buttons = held;
    p->n++;
    if (!p->on) p->on = 1;
}

static void on_event(int code, const uint8_t *p, int n)
{
    uint8_t r[24];
    switch (code) {
    case EV_INQUIRY_COMPLETE:
        s_inquiring = 0;
        break;
    case EV_INQUIRY_RESULT_EXT:
        if (n >= 15) found(0, p + 1, p[9] | p[10] << 8 | p[11] << 16, (int8_t)p[14], p + 15, n - 15);
        break;
    case EV_INQUIRY_RESULT_RSSI:
        if (n >= 15) found(0, p + 1, p[9] | p[10] << 8 | p[11] << 16, (int8_t)p[14], 0, 0);
        break;
    case EV_INQUIRY_RESULT:
        if (n >= 15) found(0, p + 1, p[10] | p[11] << 8 | p[12] << 16, 0, 0, 0);
        break;
    case EV_LE_META:
        if (n >= 12 && p[0] == LE_ADVERTISING_REPORT && p[1] == 1 && 11 + p[10] < n) found(1, p + 4, 0, (int8_t)p[11 + p[10]], p + 11, p[10]);
        break;
    case EV_CONNECTION_COMPLETE:
        if (n < 9) break;
        {
            const int li = link_of_addr(p + 3);
            if (li < 0 || s_links[li].state != LINK_CONNECTING) break;
            s_links[li].status = p[0];
            s_links[li].handle = get16(p + 1) & 0x0FFFu;
            s_links[li].state = p[0] == 0 ? LINK_UP : LINK_DOWN;
        }
        break;
    case EV_DISCONNECTION_COMPLETE:
        if (n >= 4 && (get16(p + 1) & 0x0FFFu) == s_link.handle && s_link.state == LINK_UP) {
            say("bt: the link went down (reason %02x)", p[3]);
            bt_downs[LINK_AUDIO][1 + bt_downs[LINK_AUDIO][0]++ % 7] = p[3];
            s_link.state = LINK_DOWN;
            s_lost[LINK_AUDIO] = p[3];
            s_audio.on = 0;
            audio_port(0);
            memset(s_chan, 0, sizeof s_chan);
        } else if (n >= 4 && (get16(p + 1) & 0x0FFFu) == s_links[LINK_PAD].handle && s_links[LINK_PAD].state == LINK_UP) {
            say("bt: the controller's link went down (reason %02x)", p[3]);
            bt_downs[LINK_PAD][1 + bt_downs[LINK_PAD][0]++ % 7] = p[3];
            s_links[LINK_PAD].state = LINK_DOWN;
            s_lost[LINK_PAD] = p[3];
            memset(s_chans[LINK_PAD], 0, sizeof s_chans[LINK_PAD]);
            pad_port(0);
        }
        break;
    case EV_LINK_KEY_REQUEST:           /* the key of an earlier pairing with it, if there is one */
        if (n < 6) break;
        memcpy(r, p, 6);
        {
            int k = -1;
            for (int i = 0; i < LINKS; i++) if (s_keys[i].have && !s_keys[i].bad && !memcmp(p, s_keys[i].addr, 6)) k = i;
            if (k >= 0) { memcpy(r + 6, s_keys[k].key, 16); send(OP_LINK_KEY_REPLY, r, 22); memset(r, 0, sizeof r); }
            else send(OP_LINK_KEY_NEGATIVE, r, 6);
        }
        break;
    case EV_PIN_REQUEST:                /* an old device, before Simple Pairing: the usual four zeros */
        if (n < 6) break;
        memset(r, 0, sizeof r);
        memcpy(r, p, 6); r[6] = 4; memcpy(r + 7, "0000", 4);
        send(OP_PIN_REPLY, r, 23);
        break;
    case EV_IO_CAPABILITY_REQUEST:
        if (n < 6) break;
        memcpy(r, p, 6); r[6] = IO_NO_INPUT_NO_OUTPUT; r[7] = 0; r[8] = AUTH_GENERAL_BONDING;
        send(OP_IO_CAPABILITY_REPLY, r, 9);
        break;
    case EV_USER_CONFIRM_REQUEST:
        if (n >= 6) send(OP_USER_CONFIRM_REPLY, p, 6);
        break;
    case EV_PAIRING_COMPLETE:
        if (n >= 1 && p[0]) say("bt: pairing failed (%02x)", p[0]);
        break;
    case EV_LINK_KEY_NOTIFICATION:      /* a new pairing's key: kept here, and given to core 0 to keep on the card */
        if (n < 22) break;
        {
            const int li = link_of_addr(p) == LINK_PAD ? LINK_PAD : LINK_AUDIO;
            memcpy(s_keys[li].addr, p, 6); memcpy(s_keys[li].key, p + 6, 16); s_keys[li].have = 1; s_keys[li].bad = 0;
        }
        memcpy(NETMON->bt_newkey_addr, p, 6); memcpy(NETMON->bt_newkey, p + 6, 16);
        NETMON->bt_newkey_n++;
        say("bt: paired (a new key, type %u)", n >= 23 ? p[22] : 0);
        break;
    case EV_AUTH_COMPLETE:
        if (n < 3) break;
        {
            const int li = link_of_handle(get16(p + 1) & 0x0FFFu);
            if (li < 0) break;
            s_links[li].status = p[0];
            if (p[0] == ERR_KEY_MISSING || p[0] == ERR_AUTH_FAILURE) s_keys[li].bad = 1;    /* the device forgot us: pair again next time */
            s_links[li].auth = p[0] == 0 ? 1 : -1;
        }
        break;
    case EV_ENCRYPTION_CHANGE:
        if (n < 4) break;
        {
            const int li = link_of_handle(get16(p + 1) & 0x0FFFu);
            if (li < 0) break;
            s_links[li].status = p[0];
            s_links[li].enc = p[0] == 0 && p[3] ? 1 : -1;
        }
        break;
    case EV_COMPLETED_PACKETS:
        for (int i = 0; i < p[0] && 1 + 4 * i + 3 < n; i++) s_credits += (int)get16(p + 1 + 4 * i + 2);
        s_credit_at = uvm2_now_us();
#ifdef NETMON_LOCAL
        if (s_credits > s_credits_max) s_credits = s_credits_max;       /* (some had been given back without its word, audio_service) */
#endif
        break;
    case EV_QOS_SETUP_COMPLETE:         /* status, handle, flags, service type, token rate, peak bandwidth, latency, delay variation */
        if (n >= 21 && (get16(p + 1) & 0x0FFFu) == s_links[LINK_PAD].handle) {
            say("bt: controller: quality of service: status %02x, latency %lu us", p[0], (unsigned long)(p[13] | p[14] << 8 | p[15] << 16 | (uint32_t)p[16] << 24));
            s_pad_qos = p[0];
        }
        break;
    case EV_ROLE_CHANGE:                /* status, address, the role now ours */
        if (n >= 8 && !memcmp(p + 1, s_links[LINK_PAD].addr, 6)) s_pad_role = p[0] ? -2 : p[7];
        break;
    case EV_MODE_CHANGE:                /* status, handle, mode (0 active, 2 sniff), interval */
        if (n >= 6 && (get16(p + 1) & 0x0FFFu) == s_links[LINK_PAD].handle) { s_pad_mode = p[0] ? -2 : p[3]; if (p[0]) say("bt: controller: mode change refused (status %02x)", p[0]); }
        break;
    case EV_CONNECTION_REQUEST: {       /* a device picked in the menu, switched on, calls us. Nobody else is let in. */
        const struct netmon_bt_choice c = NETMON->bt_controller, a = NETMON->bt_audio;
        if (n < 10) break;
        if (c.set && !c.le && !memcmp(p, c.addr, 6) && s_links[LINK_PAD].state == LINK_DOWN) { pad_begin(&c); s_pad.incoming = 1; }
        else if (a.set && !a.le && !memcmp(p, a.addr, 6) && s_link.state == LINK_DOWN) { audio_begin(&a); s_audio_incoming = 1; }
        else break;
        memcpy(r, p, 6); r[6] = 0;                      /* (and we lead the link, as when we call) */
        send(OP_ACCEPT_CONNECTION, r, 7);
        break;
    }
    default:
        break;
    }
}

/* A link that is up: paired (or its key checked) and encrypted. `wait_first`: the other side
 * made the link (it called us), and secures it itself with the key of its pairing: asked
 * for the same thing at the same moment, the chip answers with an error and the link is
 * none the worse (console, 2026-12-07: "encryption FAILED" on a link that had just been
 * encrypted by the other side, and we hung up on it). So it is given a moment first, and
 * what it has already done is not asked for again. */
static int link_secure(int li, int wait_first)
{
    const char *who = li == LINK_PAD ? "controller" : "audio";
    uint8_t r[8];
    if (wait_first) {
        wait_change(&s_links[li].enc, 0, 600);
        if (s_links[li].enc == 1) { say("bt: %s: it encrypted the link itself", who); return 1; }
    }
    put16(r, s_links[li].handle);
    send(OP_AUTH_REQUESTED, r, 2);
    wait_change(&s_links[li].auth, 0, PAIR_MS);
    if (s_links[li].enc == 1) { say("bt: %s: it encrypted the link itself", who); return 1; }
    if (s_links[li].auth != 1) { say("bt: %s: authentication failed (status %02x)", who, s_links[li].status); return 0; }
    s_links[li].enc = 0;
    put16(r, s_links[li].handle); r[2] = 1;
    send(OP_SET_ENCRYPTION, r, 3);
    wait_change(&s_links[li].enc, 0, 5000);
    say("bt: %s: encryption %s (status %02x)", who, s_links[li].enc == 1 ? "on" : "FAILED", s_links[li].status);
    return s_links[li].enc == 1;
}

/* The audio device's link made ready to be made: by our call, or by its own */
static void audio_begin(const struct netmon_bt_choice *a)
{
    memset(&s_link, 0, sizeof s_link);
    memset(s_chan, 0, sizeof s_chan);
    memcpy(s_link.addr, a->addr, 6);
    if (memcmp(s_key.addr, a->addr, 6)) memset(&s_key, 0, sizeof s_key);
    if (!s_key.have && a->has_key) { memcpy(s_key.addr, a->addr, 6); memcpy(s_key.key, a->key, 16); s_key.have = 1; }
    s_link.state = LINK_CONNECTING;
}
static int audio_setup(const struct netmon_bt_choice *a, int it_called);
/* The audio device picked in the menu, called. 1 if it answered and got as far as playing. */
static int audio_connect(const struct netmon_bt_choice *a)
{
    uint8_t r[16];
    char text[48];
    snprintf(text, sizeof text, "CONNECTING %.24s", a->name);
    status(NETMON_BT_ON, text);
    if (s_inquiring) { command(OP_INQUIRY_CANCEL, 0, 0, r, sizeof r, 1000); s_inquiring = 0; }
    audio_begin(a);
    memcpy(r, a->addr, 6);
    put16(r + 6, 0xCC18);                               /* every packet type */
    r[8] = 1; r[9] = 0; put16(r + 10, 0); r[12] = 1;    /* page scan mode R1; no clock offset; it may take the master's role */
    send(OP_CREATE_CONNECTION, r, 13);
    wait_change(&s_link.state, LINK_CONNECTING, PAGE_MS);
    if (s_link.state != LINK_UP) {
        say("bt: %s did not answer (status %02x)", a->name, s_link.status);
        s_link.state = LINK_DOWN;
        snprintf(text, sizeof text, "%.20s IS OFF?", a->name);
        status(NETMON_BT_ON, text);
        return 0;
    }
    return audio_setup(a, 0);
}
/* Its link up (we called it, or it called us): paired, its audio channel opened and what it
 * can play asked. 1 if it got that far. */
static int audio_setup(const struct netmon_bt_choice *a, int it_called)
{
    uint8_t r[64], caps[64];
    char text[48];
    int n;
    say("bt: %s %s, handle %03x%s", it_called ? "it called us:" : "connected to", a->name, s_link.handle, s_key.have && !s_key.bad ? " (a key is kept)" : "");
    s_trace_left = TRACE_PACKETS;
    status(NETMON_BT_ON, "PAIRING");
    if (!link_secure(LINK_AUDIO, it_called)) { status(NETMON_BT_ON, s_link.auth == 1 ? "ENCRYPTION FAILED" : "PAIRING FAILED"); goto drop; }

    uint32_t scms = 0;                  /* (the endpoints, by their place in the list, that know SCMS-T) */
    struct chan *c = l2cap_open(PSM_AVDTP);
    if (!c) { say("bt: the audio channel did not open"); status(NETMON_BT_ON, "NO AUDIO CHANNEL"); goto drop; }
    say("bt: audio signalling channel open (it takes %u bytes)", c->out_mtu);
    /* (a headset first asks what we are, over SDP, and answers nothing else meanwhile: the
     * question is put again rather than given up after one silence) */
    for (int t = 0; t < DISCOVER_TRIES; t++) {
        n = avdtp(c, AVDTP_DISCOVER, 0, 0, r, sizeof r);
        if (n >= 2 || s_link.state != LINK_UP) break;
        say("bt: avdtp: no endpoints told yet (try %d)", t + 1);
    }
    if (n < 2) { status(NETMON_BT_ON, "NO AUDIO ENDPOINTS"); goto drop; }
    say("bt: avdtp: endpoints %s", hexs(r, n));
    for (int i = 0; i + 1 < n; i += 2) {
        const uint8_t seid = r[i] & 0xFC;               /* (already in its place: the id is the top six bits) */
        const int k = avdtp(c, AVDTP_GET_CAPABILITIES, &seid, 1, caps, sizeof caps);
        for (int j = 0; j + 1 < k; j += 2 + caps[j + 1])           /* (its capabilities, one after another: category, length, body) */
            if (caps[j] == CAP_CONTENT_PROTECTION && caps[j + 1] >= 2 && caps[j + 2] == CP_SCMS_T && caps[j + 3] == 0 && i / 2 < 32) scms |= 1u << (i / 2);
        say("bt: avdtp: endpoint %u (%s, %s%s): %s", seid >> 2, r[i + 1] >> 4 == 0 ? "audio" : "other", r[i + 1] & 8 ? "sink" : "source",
            r[i] & 2 ? ", in use" : "", k > 0 ? hexs(caps, k) : "no answer");
    }
    {   /* the first audio sink that is free takes the format: 44100 Hz, two channels, 16 blocks, 8 subbands, loudness */
        int seid = -1, protect = 0;
        for (int i = 0; i + 1 < n; i += 2) if (r[i + 1] >> 4 == 0 && (r[i + 1] & 8) && !(r[i] & 2)) { seid = r[i] >> 2; protect = (scms >> (i / 2)) & 1; break; }
        if (seid < 0) { status(NETMON_BT_ON, "NO FREE AUDIO ENDPOINT"); goto drop; }
        /* A DEVICE THAT KNOWS COPY PROTECTION IS GIVEN IT. A headset (Jabra Evolve2 65) took
         * the format without it, took 68 packets a second, and played nothing (2026-12-07):
         * SCMS-T is agreed here and each packet then carries its byte, "copy freely". */
        const uint8_t conf[16] = { (uint8_t)(seid << 2), OUR_SEID << 2, CAP_MEDIA_TRANSPORT, 0, CAP_MEDIA_CODEC, 6, 0, 0,
                                   SBC_CAP_44100 | SBC_CAP_STEREO, SBC_CAP_16_BLOCKS | SBC_CAP_8_SUBBANDS | SBC_CAP_LOUDNESS, 2, BITPOOL,
                                   CAP_CONTENT_PROTECTION, 2, CP_SCMS_T, 0 };
        const uint8_t id = (uint8_t)(seid << 2);
        if (avdtp(c, AVDTP_SET_CONFIGURATION, conf, protect ? 16 : 12, caps, sizeof caps) < 0) { status(NETMON_BT_ON, "FORMAT REFUSED"); goto drop; }
        if (avdtp(c, AVDTP_OPEN, &id, 1, caps, sizeof caps) < 0) { status(NETMON_BT_ON, "STREAM NOT OPENED"); goto drop; }
        struct chan *m = l2cap_open(PSM_AVDTP);
        if (!m) { status(NETMON_BT_ON, "NO SOUND CHANNEL"); goto drop; }
        if (avdtp(c, AVDTP_START, &id, 1, caps, sizeof caps) < 0) { status(NETMON_BT_ON, "STREAM NOT STARTED"); goto drop; }
        memset(&s_audio, 0, sizeof s_audio);
        s_aq.head = s_aq.tail = s_aq.peak = 0;      /* (nothing of a past connection is sent) */
        sbc_init(&s_audio.sbc, SBC_44100, SOUND_CHANNELS, BITPOOL);
        s_audio.media = m;
        s_audio.signal_to = c->remote;
        s_audio.seid = id;
        s_audio.frames = ((int)m->out_mtu - SOUND_HEADER) / sbc_frame_bytes(&s_audio.sbc);
        if (s_audio.frames > FRAMES_PER_PACKET) s_audio.frames = FRAMES_PER_PACKET;
        if (s_audio.frames < 1) s_audio.frames = 1;
        s_audio.protect = protect;
        say("bt: sound: copy protection byte %s", protect ? "sent (the device knows SCMS-T)" : "not used");
        s_audio.tone_left = (uint32_t)((uint64_t)jingle_n * NETMON_PCM_HZ / jingle_hz);
        s_audio.due_us = uvm2_now_us();
        s_audio.on = 1;
        audio_port(1);
        say("bt: sound: endpoint %d, the sound channel takes %u bytes, %d-byte frames, %d a packet, %d packets the chip holds",
            seid, m->out_mtu, sbc_frame_bytes(&s_audio.sbc), s_audio.frames, (int)s_credits);
    }
    snprintf(text, sizeof text, "CONNECTED %.24s", a->name);
    status(NETMON_BT_ON, text);
    return 1;
drop:
    put16(r, s_link.handle); r[2] = REASON_USER_ENDED;
    send(OP_DISCONNECT, r, 3);
    wait_change(&s_link.state, LINK_UP, 2000);
    s_link.state = LINK_DOWN;
    return 0;
}

/* The controller's link, once it is up: paired (or its key checked) and encrypted. */
static int pad_secure(void) { return link_secure(LINK_PAD, 1); }
/* The controller's link made light on the radio: see OP_SWITCH_ROLE above. `ours`: we called
 * it, and so already lead. */
static void pad_tune(int ours)
{
    uint8_t r[12];
    if (!ours && s_pad_role != ROLE_MASTER) {
        s_pad_role = -1;
        memcpy(r, s_links[LINK_PAD].addr, 6); r[6] = ROLE_MASTER;
        send(OP_SWITCH_ROLE, r, 7);
        wait_change(&s_pad_role, -1, 2000);
        say("bt: controller: asked to lead its link: %s", s_pad_role == ROLE_MASTER ? "we lead" : s_pad_role == -1 ? "no answer" : "REFUSED, it leads");
    } else say("bt: controller: we lead its link");
    s_pad_mode = -1;
    put16(r, s_links[LINK_PAD].handle); put16(r + 2, SNIFF_SLOTS); put16(r + 4, SNIFF_SLOTS); put16(r + 6, SNIFF_ATTEMPT); put16(r + 8, SNIFF_TIMEOUT);
    send(OP_SNIFF_MODE, r, 10);
    wait_change(&s_pad_mode, -1, 2000);
    say("bt: controller: asked to speak every %d slots: mode %d", SNIFF_SLOTS, s_pad_mode);
    {
        uint8_t q[20];
        memset(q, 0, sizeof q);
        put16(q, s_links[LINK_PAD].handle); q[3] = QOS_BEST_EFFORT;
        q[12] = (uint8_t)PAD_LATENCY_US; q[13] = (uint8_t)(PAD_LATENCY_US >> 8); q[14] = (uint8_t)(PAD_LATENCY_US >> 16);
        memset(q + 16, 0xFF, 4);                        /* (any variation) */
        s_pad_qos = -1;
        send(OP_QOS_SETUP, q, 20);
        wait_change(&s_pad_qos, -1, 2000);
        if (s_pad_qos == -1) say("bt: controller: quality of service: no answer");
    }
    if (s_link.state == LINK_UP) {
        uint8_t pr[3], ret[8];
        put16(pr, s_link.handle); pr[2] = ACL_PRIORITY_HIGH;
        const int k = command(OP_BRCM_ACL_PRIORITY, pr, 3, ret, sizeof ret, 1000);
        say("bt: the audio link's priority raised -> %d (status %d)", k, k > 0 ? ret[0] : -1);
    }
}
static void pad_drop(void)
{
    uint8_t r[3];
    if (s_links[LINK_PAD].state == LINK_UP) {
        put16(r, s_links[LINK_PAD].handle); r[2] = REASON_USER_ENDED;
        send(OP_DISCONNECT, r, 3);
        wait_change(&s_links[LINK_PAD].state, LINK_UP, 2000);
    }
    s_links[LINK_PAD].state = LINK_DOWN;
    memset(s_chans[LINK_PAD], 0, sizeof s_chans[LINK_PAD]);
    pad_port(0);
}
/* The controller picked in the menu, called: it answers while it is in its pairing mode
 * (or switched on and looking for whoever it was paired with last). 1 if its two channels
 * opened. */
static int pad_connect(const struct netmon_bt_choice *c)
{
    uint8_t r[16];
    if (s_inquiring) { command(OP_INQUIRY_CANCEL, 0, 0, r, sizeof r, 1000); s_inquiring = 0; }
    pad_begin(c);
    memcpy(r, c->addr, 6);
    put16(r + 6, 0xCC18);
    r[8] = 1; r[9] = 0; put16(r + 10, 0); r[12] = 1;
    send(OP_CREATE_CONNECTION, r, 13);
    wait_change(&s_links[LINK_PAD].state, LINK_CONNECTING, PAGE_MS);
    if (s_links[LINK_PAD].state != LINK_UP) {
        say("bt: controller %s did not answer (status %02x)", c->name, s_links[LINK_PAD].status);
        s_links[LINK_PAD].state = LINK_DOWN;
        return 0;
    }
    say("bt: controller %s connected, handle %03x%s", c->name, s_links[LINK_PAD].handle, s_keys[LINK_PAD].have && !s_keys[LINK_PAD].bad ? " (a key is kept)" : "");
    if (!pad_secure()) { pad_drop(); return 0; }
    if (!l2cap_open_on(LINK_PAD, PSM_HID_CONTROL) || !l2cap_open_on(LINK_PAD, PSM_HID_INTERRUPT)) {
        say("bt: controller: its channels did not open");
        pad_drop();
        return 0;
    }
    s_pad.ready = 1;
    pad_port(1);
    say("bt: controller: ready");
    pad_tune(1);
    return 1;
}

static void run_forever(void)
{
    static const uint8_t mask[8] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F };     /* every event, LE's included */
    static const uint8_t ext = 2;                                                       /* inquiry results with the name in them */
    static const uint8_t le_params[7] = { 1, 0x60, 0, 0x30, 0, 0, 0 };                    /* active; every 60 ms for 30 ms */
    static const uint8_t inquiry[5] = { 0x33, 0x8B, 0x9E, INQUIRY_UNITS, 0 };            /* the general inquiry code */
    static const uint8_t one = 1;
    static uint8_t name[248] = "PiTrex";
    uint8_t r[8];
    command(OP_SET_EVENT_MASK, mask, 8, r, sizeof r, 1000);
    command(OP_WRITE_SSP_MODE, &one, 1, r, sizeof r, 1000);
    command(OP_WRITE_LOCAL_NAME, name, sizeof name, r, sizeof r, 1000);
    command(OP_WRITE_INQUIRY_MODE, &ext, 1, r, sizeof r, 1000);
    command(OP_LE_SET_SCAN_PARAMS, le_params, 7, r, sizeof r, 1000);
#ifdef NETMON_LOCAL
    {
        uint8_t room[7];
        const uint8_t on = HOST_ACL_ONLY;
        put16(room, L2CAP_MTU + 4u); room[2] = 0; put16(room + 3, HOST_PACKETS); put16(room + 5, 0);
        s_host_flow = s_host_owed = 0;
        const int a = command(OP_HOST_BUFFER_SIZE, room, 7, r, sizeof r, 1000), sa = a > 0 ? r[0] : -1;
        const int b = sa ? -1 : command(OP_SET_HOST_FLOW, &on, 1, r, sizeof r, 1000), sb = b > 0 ? r[0] : -1;
        s_host_flow = sa == 0 && sb == 0;
        say("bt: the chip told to wait for us: %d, %d", sa, sb);
    }
#endif
    say("bt: ready");
    status(NETMON_BT_ON, "READY");
    {   const uint8_t pt[2] = { (uint8_t)PAGE_SLOTS, (uint8_t)(PAGE_SLOTS >> 8) };
        command(OP_WRITE_PAGE_TIMEOUT, pt, 2, r, sizeof r, 1000); }
    int scanning = 0, listening = -1;
    uint32_t asked = NETMON->bt_connect_n, calm_from = 0;
    /* EACH DEVICE ON ITS OWN. A device switched on calls us (we listen while one is picked),
     * and that call is taken whatever the other one is doing. We call a device ourselves only
     * to see whether it is there: once as this starts, once more each time USE is pressed in
     * the menu, and a few times when its link was lost to distance. One that is off is not
     * called again and again: it calls when it is switched on. (Before, 2026-12-08: the
     * speaker was called four times, the controller's own call waited behind each, and the
     * WiFi side lost the antenna to them.) */
    struct { int left; uint32_t due_us, wait_ms; } plan[LINKS];
    for (int li = 0; li < LINKS; li++) { plan[li].left = 1; plan[li].due_us = uvm2_now_us(); plan[li].wait_ms = RETRY_MS; }
    pad_port(0);
    {   const uint8_t policy[2] = { POLICY_ROLE_SWITCH | POLICY_SNIFF, 0 };
        command(OP_WRITE_DEFAULT_POLICY, policy, 2, r, sizeof r, 1000); }
    for (;;) {
        if (bt_leaving) {
            pad_drop();                               /* this life of the monitor is ending (netsvc.c) */
            if (s_link.state == LINK_UP) {
                uint8_t d[3];
                s_audio.on = 0;
                audio_port(0);
                put16(d, s_link.handle); d[2] = REASON_USER_ENDED;
                send(OP_DISCONNECT, d, 3);
                wait_change(&s_link.state, LINK_UP, LEAVE_MS);
            }
            bt_left = 1;
            for (;;) nap(100);
        }
        const struct netmon_bt_choice a = NETMON->bt_audio, pc = NETMON->bt_controller;
        const int want[LINKS] = { a.set && !a.le, pc.set && !pc.le };
        uint32_t now = uvm2_now_us();
        if (NETMON->bt_connect_n != asked) {           /* USE in the menu: each one picked and not connected, called once more, now */
            asked = NETMON->bt_connect_n;
            for (int li = 0; li < LINKS; li++) { plan[li].left = 1; plan[li].due_us = now; plan[li].wait_ms = RETRY_MS; }
            calm_from = 0;
        }
        /* one no longer picked, or another picked instead, is let go */
        if (s_link.state == LINK_UP && (!want[LINK_AUDIO] || memcmp(a.addr, s_link.addr, 6))) {
            uint8_t d[3];
            s_audio.on = 0;
            audio_port(0);
            put16(d, s_link.handle); d[2] = REASON_USER_ENDED;
            send(OP_DISCONNECT, d, 3);
            wait_change(&s_link.state, LINK_UP, 2000);
            s_link.state = LINK_DOWN;
            s_lost[LINK_AUDIO] = 0;
            status(NETMON_BT_ON, "READY");
        }
        if (s_links[LINK_PAD].state == LINK_UP && (!want[LINK_PAD] || memcmp(pc.addr, s_links[LINK_PAD].addr, 6))) { pad_drop(); s_lost[LINK_PAD] = 0; }
        if ((want[LINK_AUDIO] || want[LINK_PAD]) != listening) {        /* listen for their calls while one is picked */
            listening = want[LINK_AUDIO] || want[LINK_PAD];
            const uint8_t scan = listening ? 2 : 0;
            command(OP_WRITE_SCAN_ENABLE, &scan, 1, r, sizeof r, 1000);
        }
        /* CALLS THAT CAME IN ARE FINISHED FIRST, whatever else is waiting: no WiFi, no quiet
         * time after a call of ours, and no other device holds them back */
        if (s_audio_incoming && s_link.state != LINK_CONNECTING) {
            s_audio_incoming = 0;
            if (s_link.state == LINK_UP) { plan[LINK_AUDIO].left = 0; if (!audio_setup(&a, 1)) status(NETMON_BT_ON, "READY"); }
            continue;
        }
        if (s_pad.incoming && s_links[LINK_PAD].state != LINK_CONNECTING) {
            s_pad.incoming = 0;
            if (s_links[LINK_PAD].state == LINK_UP) {
                plan[LINK_PAD].left = 0;
                say("bt: the controller called, handle %03x", s_links[LINK_PAD].handle);
                if (pad_secure()) { s_pad.ready = 1; pad_port(1); say("bt: controller: ready (its channels are its own to open)"); pad_tune(0); }
                else pad_drop();
            }
            continue;
        }
        /* a link lost to distance is called again a few times, each wait four times the last;
         * one the device ended (switched off) is not: it calls when it is back */
        for (int li = 0; li < LINKS; li++) {
            const int why = s_lost[li];
            if (!why) continue;
            s_lost[li] = 0;
            if (why == REASON_SUPERVISION_TIMEOUT || why == REASON_LMP_TIMEOUT) {
                plan[li].left = TRIES; plan[li].wait_ms = RETRY_MS; plan[li].due_us = now + RETRY_MS * 1000u;
                say("bt: %s: out of reach (reason %02x): called again in %d s", li == LINK_PAD ? "controller" : "audio", why, RETRY_MS / 1000);
            } else plan[li].left = 0;
        }
        if (s_links[LINK_PAD].state == LINK_UP && s_pad.ready && s_pad.reports
            && (uint32_t)(now - s_pad.touched_us) > (uint32_t)PAD_IDLE_MS * 1000u) {
            say("bt: controller: untouched for %d minutes: let go", PAD_IDLE_MS / 60000);
            pad_drop();
            s_lost[LINK_PAD] = 0;
        }
        /* THE CALLS WE MAKE. The two radios share one antenna, and a call holds it: none is
         * made while the WiFi side is joining (2026-12-07: with the speaker called first,
         * WiFi said FAILED), but not for ever (WIFI_WAIT_MS: "it says waiting for wifi, and
         * never connects"); and after one nobody answered, none for CALM_MS. One at a time
         * (the chip calls one device at once), the one due first. */
        int pick = -1;
        for (int li = 0; li < LINKS; li++)
            if (want[li] && s_links[li].state == LINK_DOWN && plan[li].left > 0 && (int32_t)(now - plan[li].due_us) >= 0
                && (pick < 0 || (int32_t)(plan[li].due_us - plan[pick].due_us) < 0)) pick = li;
        {
            static uint32_t busy_since;
            const int wifi_busy = (NETMON->order & NETMON_ORDER_WIFI) && NETMON->state != NETMON_UP && NETMON->state != NETMON_FAILED;
            if (!wifi_busy) busy_since = 0;
            else if (!busy_since) busy_since = now | 1u;
            if (pick >= 0 && busy_since && (uint32_t)(now - busy_since) < (uint32_t)WIFI_WAIT_MS * 1000u) {
                if (pick == LINK_AUDIO) status(NETMON_BT_ON, "WAITING FOR WIFI");
                pick = -1;
            } else if (s_link.state == LINK_DOWN && !memcmp(NETMON->bt_status, "WAITING FOR WIFI", 16)) status(NETMON_BT_ON, "READY");
        }
        if (calm_from && (uint32_t)(now - calm_from) < (uint32_t)CALM_MS * 1000u) pick = -1;
        else calm_from = 0;
        if (pick >= 0) {
            plan[pick].left--;
            plan[pick].due_us = now + plan[pick].wait_ms * 1000u;
            plan[pick].wait_ms *= 4u;
            if (pick == LINK_AUDIO) audio_connect(&a); else pad_connect(&pc);
            if (s_links[pick].state == LINK_UP) plan[pick].left = 0;
            else calm_from = uvm2_now_us() | 1u;
            continue;
        }
        /* the search, only while it is looked at */
        const int look = NETMON->bt_scan != 0;      /* (also with a device connected: its sound may stumble while a list is open) */
        if (look != scanning) {
            const uint8_t le[2] = { (uint8_t)look, 1 };                 /* on or off; each advertiser once */
            command(OP_LE_SET_SCAN_ENABLE, le, 2, r, sizeof r, 1000);
            if (!look && s_inquiring) { command(OP_INQUIRY_CANCEL, 0, 0, r, sizeof r, 1000); s_inquiring = 0; }
            scanning = look;
            if (s_link.state == LINK_DOWN) status(NETMON_BT_ON, look ? "SEARCHING" : "READY");
        }
        if (scanning && !s_inquiring) {
            if (!send(OP_INQUIRY, inquiry, 5)) return;
            s_inquiring = 1;
        }
        if (s_audio.on) { audio_service(); pump(2); }
        else pump(100);
    }
}

void bt_worker(void *arg)
{
    uint8_t r[255];
    int n;
    (void)arg;
    bt_report[0] = 0;
    { extern void netmon_publish_ring(void); netmon_publish_ring(); }
again:
    audio_port(0);
    status(NETMON_BT_STARTING, "RESET");
    say("bt: pins before: 30-33 fn %lu %lu %lu %lu, BT_ON(%d) fn %lu, 32 kHz(43) fn %lu, core clock given %lu Hz",
        (unsigned long)sdio_gpio_fsel(PIN_CTS), (unsigned long)sdio_gpio_fsel(PIN_RTS), (unsigned long)sdio_gpio_fsel(PIN_TXD),
        (unsigned long)sdio_gpio_fsel(PIN_RXD), PIN_BT_ON, (unsigned long)sdio_gpio_fsel(PIN_BT_ON), (unsigned long)sdio_gpio_fsel(PIN_LPO),
        (unsigned long)NETMON->core_hz);
    n = -1;
    for (int k = 0; k < CORE_HZ_CANDIDATES && n < 1; k++) {
        s_core_hz = NETMON->core_hz ? NETMON->core_hz : core_hz_guess[k];
        sdio_gpio_out(PIN_BT_ON, 0);
        uart_init(BAUD_AFTER_RESET);
        uart_pins();
        sdio_gpio_pullup(PIN_CTS);
        sdio_gpio_pullup(PIN_RXD);
        nap(50);
        sdio_gpio_out(PIN_BT_ON, 1);
        nap(200);
        while (uart_has()) { (void)uart_get(); bt.rx_dropped++; }          /* what the pins' change put in */
        n = command(OP_RESET, 0, 0, r, sizeof r, 1000);
        say("bt: reset with the port's clock taken as %lu Hz -> %d (status %d)  rx %lu tx %lu dropped %lu", (unsigned long)s_core_hz, n, n > 0 ? r[0] : -1,
            (unsigned long)bt.rx_bytes, (unsigned long)bt.tx_bytes, (unsigned long)bt.rx_dropped);
        if (NETMON->core_hz) break;
    }
    if (n < 1 || r[0] != 0) { status(NETMON_BT_FAILED, "THE CHIP DOES NOT ANSWER"); return; }
    {   /* the flow control, in the polarity that lets a command through and its answer back */
        int ok = 0;
        for (int k = 0; k < UART_FLOW_WAYS && !ok; k++) {
            uart_drain();
            uart_flow(k);
            nap(5);
            n = command(OP_READ_LOCAL_NAME, 0, 0, r, sizeof r, 500);       /* an answer of 250 bytes: it needs the chip to wait */
            say("bt: flow control, way %d -> %d, overruns %lu, port status %08lx", k, n, (unsigned long)bt.rx_overruns, (unsigned long)uart_status());
            ok = n >= 249 && r[0] == 0;
            if (!ok) { nap(300); while (uart_has()) { (void)uart_get(); } }
        }
        if (!ok) { status(NETMON_BT_FAILED, "NO FLOW CONTROL"); return; }
    }
    n = command(OP_READ_BD_ADDR, 0, 0, r, sizeof r, 1000);
    if (n >= 7) say("bt: address %02x:%02x:%02x:%02x:%02x:%02x", r[6], r[5], r[4], r[3], r[2], r[1]);
    identity("rom");
    /* THE PATCH FOR THIS CHIP: the board's own, or the other one's when the ROM says it is that
     * one (a Zero 2 W with the Zero W's chip, 2026-12-21: netmon.h) */
    const uint8_t *pd = NETMON->bt_patch;
    uint32_t pl = NETMON->bt_patch_len;
    if (NETMON->file_alt_magic == NETMON_FILE_ALT_MAGIC && NETMON->bt_patch_alt && NETMON->bt_patch_alt_len
        && NETMON->bt_patch_alt_name[0] && strstr(s_rom_name, NETMON->bt_patch_alt_name)) {
        pd = NETMON->bt_patch_alt; pl = NETMON->bt_patch_alt_len;
        say("bt: the chip is %s: its own patch, not the board's", NETMON->bt_patch_alt_name);
    }
    if (!pd || !pl) { say("bt: no patch file given"); status(NETMON_BT_FAILED, "NO PATCH FILE IN WIFI/"); return; }
    status(NETMON_BT_STARTING, "PATCH");
    {
        const uint32_t len = pl;
        uint8_t *copy = malloc(len);                    /* (core 0's memory is the next program's) */
        if (!copy) return;
        memcpy(copy, pd, len);
        const int ok = patch(copy, len);
        free(copy);
        if (!ok) { status(NETMON_BT_FAILED, "THE PATCH DID NOT LOAD"); return; }
    }
    n = command(OP_RESET, 0, 0, r, sizeof r, 1000);
    say("bt: reset after the patch -> %d (status %d)", n, n > 0 ? r[0] : -1);
    if (n < 1 || r[0] != 0) { status(NETMON_BT_FAILED, "NO ANSWER AFTER THE PATCH"); return; }
    identity("patched");
    {   /* the working speed: the chip answers at the old one, then both sides change */
        const uint32_t w = s_baud_working;
        const uint8_t baud[6] = { 0, 0, (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)(w >> 16), (uint8_t)(w >> 24) };
        n = command(OP_SET_BAUD, baud, 6, r, sizeof r, 1000);
        uart_drain();
        nap(10);
        uart_init(w);
        nap(10);
        const int m = command(OP_READ_BUFFER_SIZE, 0, 0, r, sizeof r, 1000);
        say("bt: %lu baud -> %d, then asked at it -> %d: %s", (unsigned long)w, n, m,
            m >= 8 && r[0] == 0 ? "ok" : "NO ANSWER");
        if ((m < 8 || r[0] != 0) && w != BAUD_SAFE) { s_baud_working = BAUD_SAFE; goto again; }      /* from the chip's reset, at the slower one */
        if (m < 8 || r[0] != 0) { status(NETMON_BT_FAILED, "NO ANSWER AT THE NEW SPEED"); return; }
        s_credits = s_credits_max = r[4] | r[5] << 8;
        say("bt: the chip holds %d packets of %d bytes", (int)s_credits, r[1] | r[2] << 8);
    }
    run_forever();
    bt.up = 1;
}
