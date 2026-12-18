/* load.c — see load.h.
 *
 * THE PROTOCOL, over UDP port LOAD_PORT, every number little-endian:
 *     "VXL1" type[1] 0 0 0 a[4] b[4] payload
 *   BEGIN 1  a = the image's length, b = its CRC-32 (zlib's)     -> ACK  0x81  a = next offset wanted, b = status
 *   DATA  2  a = offset, payload = bytes from there              -> ACK  0x81  (the same)
 *   RUN   3                                                      -> DONE 0x83  a = status, b = the CRC computed here
 *   PEEK  4  a = address, b = bytes (at most 1024)                -> 0x84  a = address, b = bytes, payload = memory
 *   POKE  5  a = address, payload = bytes to write there          -> 0x85  a = address, b = bytes written
 * (PEEK and POKE are a development tool: they trust the address.)
 *   SAVE  6  payload = a path on the card                          -> 0x86  a = 1 written, b = crc32 read back
 *            the received image (whole, as for RUN) is written there instead of started.
 *            The writing is load_poll's, from the program's own process: this handler
 *            runs inside the driver's, where the card must not be touched (sdmux.c).
 * Data is taken only in order: anything else is answered with the offset wanted, and the
 * sender goes back to it. A status is one of LOAD_* (load.h).
 *
 * STARTING IT. This program runs at 0x8000, where the image has to go, and the received
 * copy sits in the heap above it. So the last step is a few instructions copied to just
 * past the received image (load_tramp, below): with the MMU and caches off they move the
 * image down — ascending, so an overlap is harmless — and jump to it, with r0-r2 as the
 * firmware gave them, exactly as the menu starts a program (uvm2_pitrex_loader.c).
 */
#include <stdlib.h>
#include <string.h>
#include "uvm2_pitrex_cpu.h"
#include "uvm2_pitrex.h"
#include "baremetal/pi_support.h"
#include "uvm2_sd.h"
#include "baremetal/globalVars.h"
#include "net.h"
#include "sdio.h"
#include "load.h"

uint32_t uvm2_now_us(void);

enum { T_LAUNCH = 9, T_LAUNCHED = 0x89 };   /* (wifipush.py --launch; netmon/recv.c has the same numbers) */
enum { HDR = 16, T_BEGIN = 1, T_DATA = 2, T_RUN = 3, T_PEEK = 4, T_POKE = 5, T_SAVE = 6,
       T_ACK = 0x81, T_DONE = 0x83, T_PEEKED = 0x84, T_POKED = 0x85, T_SAVED = 0x86, PEEK_MAX = 1024, SAVE_PATH = 64,
       PROGRAM_ADDR = 0x8000, WL_ON_PIN = 41, TRAMP_ROOM = 256 };
/* The image, its copy and the mover all fit below this: the kernel's park code and stacks
 * start at 0x3b00000 (the baremetal tree's memory.txt). */
#define LOAD_CEILING 0x3A00000u
/* ...unless the receiver is the resident menu: it and its heap are above all that, at 64 MB
 * (LOADER_START, globalVars.h), where nothing of the program being placed reaches. */
#define RESIDENT_FLOOR 0x4000000u
#define RECEIVE_MAX    0x3A00000u

struct load_state load;
#ifdef LOAD_PAD_BYTES
/* AN EXPERIMENT: this much read-only filler, so that every variable of this build sits at
 * another address than in the build on the card (see the notes on core 1's stale data). */
__attribute__((used)) const volatile unsigned char load_pad[LOAD_PAD_BYTES] = { 1 };
#endif
static uint8_t *s_buf;
static uint32_t s_crc;

/* THE CACHES BEFORE THE JUMP. The Zero 2's Cortex-A53: the instruction cache and the branch
 * predictor invalidated (this program's last instructions are still cached for their
 * addresses), then DSB and ISB. The first Zero's ARM1176 (ARMv6) has neither instruction: the
 * same barriers are CP15 operations there, and its data cache is not seen by instruction
 * fetches, so the copy is CLEANED out of it first (ARM1176 TRM, c7 operations).
 * 2026-12-18 on a Zero W: with a single invalidate the received image never started (black,
 * its first C never reached); the same code with four instructions more before the jump (the
 * LED marks) started every time. The erratum's workaround is what makes that not luck. */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define LOAD_TRAMP_SYNC \
        "    mcr  p15, 0, r12, c7, c5, 0\n"     /* ICIALLU */ \
        "    mcr  p15, 0, r12, c7, c5, 6\n"     /* BPIALL */  \
        "    dsb\n"                                           \
        "    isb\n"
#else
#define LOAD_TRAMP_SYNC \
        "    mcr  p15, 0, r12, c7, c10, 0\n"    /* clean the whole data cache */          \
        "    mcr  p15, 0, r12, c7, c10, 4\n"    /* data synchronisation barrier (DSB) */  \
        "    mcr  p15, 0, r12, c7, c5, 0\n"     /* invalidate the instruction cache, */  \
        "    mcr  p15, 0, r12, c7, c5, 0\n"     /* four times and then eleven NOPs: */   \
        "    mcr  p15, 0, r12, c7, c5, 0\n"     /* ARM1176 erratum 411920, one can    */ \
        "    mcr  p15, 0, r12, c7, c5, 0\n"     /* leave lines valid (Linux does it so) */ \
        "    nop\n    nop\n    nop\n    nop\n    nop\n    nop\n"                    \
        "    nop\n    nop\n    nop\n    nop\n    nop\n"                                \
        "    mcr  p15, 0, r12, c7, c5, 6\n"     /* flush the branch target cache */       \
        "    mcr  p15, 0, r12, c7, c5, 4\n"     /* flush the prefetch buffer (ISB) */
#endif

/* THE FIRST ZERO'S LED THROUGH THE START (GPIO 47, lit when low; the caller has made it an
 * output): lit while the image is moved, dark just before the jump. A start that dies leaves
 * it lit if the move never ended (2026-12-18: images started this way stayed black). Only
 * r3 and r12 are free at both points, so the address is built in them. */
#if defined(__ARM_ARCH) && __ARM_ARCH >= 7
#define LOAD_TRAMP_MARK_START
#define LOAD_TRAMP_MARK_END
#else
#define LOAD_TRAMP_MARK_START \
        "    mov  r12, #0x20000000\n"                        \
        "    orr  r12, r12, #0x200000\n"  /* the GPIO block */ \
        "    mov  r3, #0x8000\n"                             \
        "    str  r3, [r12, #0x2C]\n"     /* GPCLR1 bit 15: lit */
#define LOAD_TRAMP_MARK_END \
        "    mov  r12, #0x20000000\n"                        \
        "    orr  r12, r12, #0x200000\n"                     \
        "    mov  r3, #0x8000\n"                             \
        "    str  r3, [r12, #0x20]\n"     /* GPSET1 bit 15: dark */
#endif

extern const uint32_t load_tramp[], load_tramp_end[];
/* void load_tramp(const void *src, uint32_t bytes, const uint32_t *boot_r0_r2): position
 * independent, and it reads nothing of this program once it runs */
__asm__(".pushsection .text.load_tramp,\"ax\",%progbits\n"
        ".arm\n.align 2\n.global load_tramp\nload_tramp:\n"
        LOAD_TRAMP_MARK_START
        "    mov  r3, #0x8000\n"
        "1:  ldr  r12, [r0], #4\n"
        "    str  r12, [r3], #4\n"
        "    subs r1, r1, #4\n"
        "    bgt  1b\n"
        "    mov  r12, #0\n"
        LOAD_TRAMP_SYNC
        LOAD_TRAMP_MARK_END

        "    ldr  r0, [r2]\n"
        "    ldr  r1, [r2, #4]\n"
        "    ldr  r2, [r2, #8]\n"
        "    mov  r3, #0x8000\n"
        "    bx   r3\n"
        ".global load_tramp_end\nload_tramp_end:\n"
        ".popsection\n");

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint32_t load_crc32(const uint8_t *p, uint32_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void answer(const struct net_peer *to, int type, uint32_t a, uint32_t b)
{
    uint8_t h[HDR] = { 'V', 'X', 'L', '1', (uint8_t)type };
    put32(h + 8, a);
    put32(h + 12, b);
    net_udp_send(to, LOAD_PORT, h, HDR);
}

static struct { int pending, done; uint32_t ok, crc; char path[SAVE_PATH]; struct net_peer peer; } s_save;

/* A FILE ON THE CARD STARTED BY WHOEVER CAN (wifipush.py --launch PATH): only a resident
 * program, the menu, starts one the way a selection does; it says so by defining
 * load_launch_file. The answers are netmon/recv.c's: 1 asked, 2 taken (ok 0: it could not). */
__attribute__((weak)) int load_launch_file(const char *path) { (void)path; return 0; }
__attribute__((weak)) int load_launch_file_here(void) { return 0; }
static struct { int pending, done, ok; char path[SAVE_PATH]; } s_launch;

/* THE IMAGE RECEIVED WHOLE: started here (load_launch) unless the program has its own way,
 * the menu's (save it to the card and start it as a selection). */
const void *load_image(void) { return s_buf; }
__attribute__((weak)) void load_run_received(void) { load_launch(); }

void load_poll(void)
{
    static uvm2_sd_file f;
    static uint8_t piece[4096];
    if (s_launch.pending) {
        s_launch.pending = 0;
        s_launch.ok = load_launch_file(s_launch.path);       /* back only if it could not */
        s_launch.done = 1;
    }
    if (!s_save.pending) return;
    s_save.ok = uvm2_sd_write(s_save.path, s_buf, load.total) ? 1u : 0u;
    uint32_t c = 0xFFFFFFFFu, n;
    memset(&f, 0, sizeof f);
    if (s_save.ok && uvm2_sd_open(s_save.path, &f)) {
        while ((n = uvm2_sd_next(&f, piece, sizeof piece)) != 0)
            for (uint32_t i = 0; i < n; i++) {
                c ^= piece[i];
                for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
            }
        uvm2_sd_close(&f);
    }
    s_save.crc = ~c;
    s_save.pending = 0; s_save.done = 1;
    answer(&s_save.peer, T_SAVED, s_save.ok, s_save.crc);
}

static void on_udp(const struct net_peer *from, unsigned to_port, const uint8_t *d, int len)
{
    if (to_port != LOAD_PORT || len < HDR || memcmp(d, "VXL1", 4) || load.ready) return;
    const uint32_t a = le32(d + 8), b = le32(d + 12);
    if (d[4] == T_PEEK || d[4] == T_POKE) {
        static uint8_t out[HDR + PEEK_MAX];
        const uint32_t n = d[4] == T_PEEK ? (b > PEEK_MAX ? PEEK_MAX : b) : (uint32_t)(len - HDR);
        memset(out, 0, HDR);
        memcpy(out, "VXL1", 4);
        out[4] = d[4] == T_PEEK ? T_PEEKED : T_POKED;
        put32(out + 8, a);
        put32(out + 12, n);
        if (d[4] == T_PEEK) memcpy(out + HDR, (const void *)(uintptr_t)a, n);
        else memcpy((void *)(uintptr_t)a, d + HDR, n);
        net_udp_send(from, LOAD_PORT, out, d[4] == T_PEEK ? (int)(HDR + n) : HDR);
        return;
    }
    if (d[4] == T_LAUNCH) {
        const int n = len - HDR;
        if (n <= 0 || n >= SAVE_PATH) return;
        if (!load_launch_file_here()) { answer(from, T_LAUNCHED, 2, 0); return; }
        if ((s_launch.pending || s_launch.done) && !memcmp(s_launch.path, d + HDR, (size_t)n) && s_launch.path[n] == 0) {
            answer(from, T_LAUNCHED, s_launch.done ? 2u : 1u, (uint32_t)s_launch.ok);
            if (s_launch.done) s_launch.done = 0;
            return;
        }
        memcpy(s_launch.path, d + HDR, (size_t)n);
        s_launch.path[n] = 0;
        s_launch.done = 0; s_launch.pending = 1;
        answer(from, T_LAUNCHED, 1, 0);
        return;
    }
    if (d[4] == T_SAVE) {
        const int n = len - HDR;
        if (s_save.pending || n <= 0 || n >= SAVE_PATH) return;
        if (!s_buf || load.got != load.total || load_crc32(s_buf, load.total) != s_crc) { answer(from, T_SAVED, 0, 0); return; }
        if (s_save.done && !memcmp(s_save.path, d + HDR, (size_t)n) && s_save.path[n] == 0) {   /* asked again */
            answer(from, T_SAVED, s_save.ok, s_save.crc);
            return;
        }
        memcpy(s_save.path, d + HDR, (size_t)n);
        s_save.path[n] = 0;
        s_save.peer = *from;
        s_save.done = 0; s_save.pending = 1;
        return;
    }
    load.packets++;
    switch (d[4]) {
    case T_BEGIN:
        if (s_buf && load.total == a && s_crc == b && load.got == 0) break;   /* the same one again */
        free(s_buf);
        s_buf = 0;
        s_save.done = 0;
        load.total = a; load.got = 0; s_crc = b;
        if (a == 0 || a > RECEIVE_MAX || (s_buf = malloc(((size_t)a + 3u & ~(size_t)3u) + TRAMP_ROOM)) == 0
            || ((uintptr_t)s_buf + a + TRAMP_ROOM > LOAD_CEILING && (uintptr_t)s_buf < RESIDENT_FLOOR)) {
            free(s_buf);
            s_buf = 0;
            load.status = LOAD_TOO_BIG;
            answer(from, T_ACK, 0, LOAD_TOO_BIG);
            return;
        }
        load.status = LOAD_RECEIVING;
        break;
    case T_DATA: {
        const uint32_t n = (uint32_t)(len - HDR);
        if (!s_buf) { answer(from, T_ACK, 0, LOAD_WAITING); return; }
        if (a == load.got && n <= load.total - load.got) {
            memcpy(s_buf + load.got, d + HDR, n);
            load.got += n;
        } else
            load.out_of_order++;
        break;
    }
    case T_RUN: {
        if (!s_buf || load.got != load.total) { answer(from, T_DONE, LOAD_RECEIVING, 0); return; }
        const uint32_t c = load_crc32(s_buf, load.total);
        if (c != s_crc) { load.status = LOAD_BAD_CRC; answer(from, T_DONE, LOAD_BAD_CRC, c); return; }
        load.status = LOAD_READY;
        load.ready = 1;
        load.ready_ms = uvm2_now_us() / 1000u;
        answer(from, T_DONE, LOAD_READY, c);
        return;
    }
    default:
        return;
    }
    answer(from, T_ACK, load.got, load.status);
}

void load_init(void)
{
    memset(&load, 0, sizeof load);
#ifdef LOAD_PAD_BYTES
    load.packets = load_pad[LOAD_PAD_BYTES - 1];      /* (0: only so the linker keeps the filler) */
#endif
    net_udp_listen(on_udp);
}

/* CORE 1 MUST NOT KEEP THIS PROGRAM'S DATA. Parked, it still holds in its own data cache
 * the lines it last read: among them uvm2_pitrex_park_request = 1, the order that parked
 * it. The image is put in place with the caches off, and the next program clears its .bss
 * before it turns them on, so nothing tells core 1 those lines changed; started again in a
 * program whose variables are at the same addresses, it reads the old order and parks at
 * its first list. Seen on the console 2026-12-07: this loader started by itself came up
 * with everything running and a black screen; the same image with 1 MB of filler in front
 * (every variable elsewhere) came up fine.
 *
 * So, while the caches are still on: this core writes every line of the program's memory
 * back to itself. A write takes the line for this core alone, which is what makes every
 * other core drop its copy. */
extern char __end__[];
void *_sbrk(int);                      /* the heap's top, as malloc moves it (cstubs.c) */
#define CACHE_LINE 64u
static void take_every_line(void)
{
    const uintptr_t top = (uintptr_t)_sbrk(0) > (uintptr_t)__end__ ? (uintptr_t)_sbrk(0) : (uintptr_t)__end__;
    for (uintptr_t a = PROGRAM_ADDR; a < top; a += CACHE_LINE) {
        volatile uint32_t *p = (volatile uint32_t *)a;
        *p = *p;
    }
    PITREX_DSB();
}

void load_launch(void)
{
    if (!uvm2_pitrex_park_core1()) { load.status = LOAD_NOT_PARKED; load.ready = 0; return; }
    sdio_gpio_out(WL_ON_PIN, 0);                /* the WiFi chip off */
    sdio_card_back();                           /* the card as its driver left it (a no-op if not kept) */
    sdio_pins_to_card();
    load_tramp_launch(s_buf, load.total);
}

/* The start itself, shared with launchtest.c: `buf` must have TRAMP_ROOM bytes free past
 * the image (rounded to words) for the mover. */
void load_tramp_launch(const void *buf, uint32_t total)
{
    const uint32_t bytes = (total + 3u) & ~3u;
    uint32_t *tramp = (uint32_t *)((uint8_t *)buf + bytes);
    take_every_line();
    memcpy(tramp, load_tramp, (size_t)((const uint8_t *)load_tramp_end - (const uint8_t *)load_tramp));
    /* No interrupt from here on: the copy overwrites this program's code, its handlers
     * included, and the next program turns them on itself if it wants them. */
    __asm__ volatile("cpsid if" ::: "memory");
    PITREX_ISB(); PITREX_DSB(); PITREX_DMB();
    PITREX_CLEAN_DATA();
    mmu_disable();
    cache_flush();
    ((void (*)(const void *, uint32_t, const uint32_t *))tramp)(buf, bytes, (const uint32_t *)R0_STORE);
    for (;;) { }
}
