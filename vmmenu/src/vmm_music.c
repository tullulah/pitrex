/* vmm_music.c — the menu's music: menu.ym at the card's top, the tune the baremetal tree's own
 * loader played behind its menu (loader/ymStuff.i), played here the same way — the PSG's
 * registers, one frame of them per player tick, in a loop — on the SDK.
 *
 * THE FILE is a YM5! or YM6! (the Atari ST register dump format, uncompressed: an LHA-packed
 * .ym is refused, and the menu is silent). Its header names the clock it was recorded for
 * (the ST's YM2149: 2 MHz) and how often a frame plays (50 Hz). The Vectrex's AY-3-8912 runs
 * from the bus clock, UVM2_BUS_HZ, so every period in the file (tone, noise, envelope) is
 * scaled by the ratio of the two: played as written, the tune sounds a fourth lower than it
 * was made. The baremetal tree's player did write them as they were.
 *
 * PORT A IS THE CONTROLLERS. Register 7 also says which way the PSG's own I/O port faces, and
 * the Vectrex reads its buttons through it: bits 6 and 7 are kept clear (input), whatever the
 * file says. Register 13 written restarts the envelope, so the file's 0xFF there means "leave
 * it", as in every YM player.
 *
 * WHEN: the writes go between frames (vmm_music_frame, from sendframe after the frame is out),
 * through the SDK's PSG queue on two cores (core 1 drains it between lists) and directly on
 * one. A BLUETOOTH SPEAKER, while one is connected, has the tune instead of the console's:
 * the same registers through psg_bt.c, tick by tick on the sound's own clock, and the PSG's
 * volumes at 0. Whichever takes over goes on from where the other was.
 * Ticks follow the time, not the frame count: a menu frame is not the file's 20 ms. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "uvm2_bus.h"
#include "uvm2_input.h"
#include "baremetal/ff.h"
#include "vmm_music.h"
#include "psg_bt.h"

#define MUSIC_FILE      "/menu.ym"
#define MUSIC_MAX_BYTES (512u * 1024u)     /* a menu tune; the loader allowed 200 KB */
#define YM_REGS_IN_FILE 16u                /* a YM5 frame: 14 PSG registers and 2 for effects */
#define PSG_REGS        14u
#define REG_MIXER       7u
#define REG_ENV_SHAPE   13u
#define ENV_UNCHANGED   0xFFu
#define MIXER_IO_BITS   0xC0u              /* the I/O port direction bits of register 7 */
#define MIXER_ALL_OFF   0x3Fu
#define US_PER_SECOND   1000000u

extern uint32_t uvm2_now_us(void);
#ifdef UVM2_DUAL_CORE
void uvm2_psg_queue(uint32_t reg, uint32_t value);     /* uvm2_core1.c */
#define PSG(r, v) uvm2_psg_queue((r), (v))
#else
#define PSG(r, v) uvm2_psg_write((r), (v))
#endif

static uint8_t *s_frames;                  /* PSG_REGS per frame, the periods already scaled */
static uint32_t s_count, s_loop, s_hz;
static uint32_t s_start_us, s_played;      /* the tick the last write was, + 1; 0: none yet */
static uint8_t  s_last[PSG_REGS];
static int      s_on;

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }

static uint32_t scaled(uint32_t period, uint32_t clock, uint32_t max)
{
    const uint64_t p = ((uint64_t)period * UVM2_BUS_HZ + clock / 2u) / clock;
    return p > max ? max : (uint32_t)p;
}

/* One frame of the file (16 registers, as read) into PSG_REGS registers for the Vectrex. */
static void convert(const uint8_t *in, uint8_t *out, uint32_t clock)
{
    for (uint32_t ch = 0; ch < 3u; ch++) {                 /* tone periods, 12 bits */
        const uint32_t p = scaled(in[ch * 2u] | (uint32_t)(in[ch * 2u + 1u] & 0x0Fu) << 8, clock, 0x0FFFu);
        out[ch * 2u] = (uint8_t)p;
        out[ch * 2u + 1u] = (uint8_t)(p >> 8);
    }
    out[6] = (uint8_t)scaled(in[6] & 0x1Fu, clock, 0x1Fu); /* noise period, 5 bits */
    out[REG_MIXER] = (uint8_t)(in[REG_MIXER] & MIXER_ALL_OFF);
    for (uint32_t ch = 0; ch < 3u; ch++) out[8u + ch] = in[8u + ch] & 0x1Fu;
    const uint32_t env = scaled(in[11] | (uint32_t)in[12] << 8, clock, 0xFFFFu);
    out[11] = (uint8_t)env;
    out[12] = (uint8_t)(env >> 8);
    out[REG_ENV_SHAPE] = in[REG_ENV_SHAPE] == ENV_UNCHANGED ? ENV_UNCHANGED : (in[REG_ENV_SHAPE] & 0x0Fu);
}

/* The file, decoded; 0 if there is none or it is not one this reads. */
static int load(void)
{
    FIL f;
    UINT got = 0;
    if (f_open(&f, MUSIC_FILE, FA_READ) != FR_OK) return 0;
    const uint32_t size = (uint32_t)f_size(&f);
    uint8_t *raw = size && size <= MUSIC_MAX_BYTES ? malloc(size) : 0;
    if (raw && f_read(&f, raw, size, &got) != FR_OK) got = 0;
    f_close(&f);
    if (!raw || got != size || size < 34u || memcmp(raw, "YM", 2) != 0 || (raw[2] != '5' && raw[2] != '6')
        || memcmp(raw + 4, "LeOnArD!", 8) != 0) { free(raw); return 0; }

    uint32_t at = 12;
    const uint32_t count = be32(raw + at);       at += 4;
    const uint32_t attributes = be32(raw + at);  at += 4;
    uint32_t drums = be16(raw + at);             at += 2;
    const uint32_t clock = be32(raw + at);       at += 4;
    const uint32_t hz = be16(raw + at);          at += 2;
    const uint32_t loop = be32(raw + at);        at += 4;
    at += 2u + be16(raw + at);                   /* the "future data" the header announces */
    while (drums-- && at + 4u <= size) at += 4u + be32(raw + at);
    for (int s = 0; s < 3 && at < size; s++) at += (uint32_t)strnlen((const char *)raw + at, size - at) + 1u;
    const int interleaved = attributes & 1u;
    if (!count || !clock || !hz || at + count * YM_REGS_IN_FILE > size) { free(raw); return 0; }

    s_frames = malloc(count * PSG_REGS);
    if (!s_frames) { free(raw); return 0; }
    for (uint32_t i = 0; i < count; i++) {
        uint8_t in[YM_REGS_IN_FILE];
        for (uint32_t r = 0; r < YM_REGS_IN_FILE; r++)
            in[r] = interleaved ? raw[at + r * count + i] : raw[at + i * YM_REGS_IN_FILE + r];
        convert(in, s_frames + i * PSG_REGS, clock);
    }
    free(raw);
    s_count = count;
    s_loop = loop < count ? loop : 0;
    s_hz = hz;
    return 1;
}

static uint32_t frame_at(uint64_t tick)
{
    return tick < s_count ? (uint32_t)tick : s_loop + (uint32_t)((tick - s_count) % (s_count - s_loop));
}
static void silence(void)
{
    for (uint32_t r = 8; r <= 10u; r++) PSG(r, 0);   /* the three volumes */
    PSG(REG_MIXER, MIXER_ALL_OFF);
}
/* ── the tune on the Bluetooth speaker: 1 while it has it ── */
static int      s_bt;
static uint64_t s_bt_tick;
static uint32_t s_bt_left;                 /* samples of that tick still to render */
static int on_bluetooth(void)
{
    const int bt = psg_bt_on();
    if (bt && !s_bt) {
        silence();
        s_bt_tick = (uint64_t)(uvm2_now_us() - s_start_us) * s_hz / US_PER_SECOND;
        s_bt_left = 0;
    } else if (!bt && s_bt) {                      /* it went: the console goes on from that tick */
        memset(s_last, 0xFF, sizeof s_last);
        s_start_us = uvm2_now_us() - (uint32_t)((uint64_t)frame_at(s_bt_tick) * US_PER_SECOND / s_hz);
        s_played = 0;
    }
    s_bt = bt;
    if (!bt) return 0;
    for (int room = psg_bt_space(); room > 0; ) {
        if (!s_bt_left) {
            const uint8_t *regs = s_frames + frame_at(s_bt_tick++) * PSG_REGS;
            for (uint32_t r = 0; r < PSG_REGS; r++)
                if (r != REG_ENV_SHAPE || regs[r] != ENV_UNCHANGED) psg_bt_write((int)r, regs[r]);
            s_bt_left = PSG_BT_HZ / s_hz;
        }
        const int n = room < (int)s_bt_left ? room : (int)s_bt_left;
        psg_bt_render(n);
        s_bt_left -= (uint32_t)n;
        room -= n;
    }
    return 1;
}

void vmm_music_start(void)
{
    if (s_on) return;
    if (!s_frames && !load()) return;
    memset(s_last, 0xFF, sizeof s_last);           /* nothing written yet: every register goes */
    s_start_us = uvm2_now_us();
    s_played = 0;
    s_on = 1;
}

void vmm_music_frame(void)
{
    if (!s_on || on_bluetooth()) return;
    const uint64_t tick = (uint64_t)(uvm2_now_us() - s_start_us) * s_hz / US_PER_SECOND;
    if (s_played && tick + 1u == s_played) return;  /* still the same frame of the tune */
    s_played = (uint32_t)tick + 1u;
    const uint8_t *regs = s_frames + frame_at(tick) * PSG_REGS;
    for (uint32_t r = 0; r < PSG_REGS; r++) {
        if (r == REG_ENV_SHAPE) {
            if (regs[r] != ENV_UNCHANGED) PSG(r, regs[r]);
            continue;
        }
        if (regs[r] == s_last[r]) continue;
        s_last[r] = regs[r];
        PSG(r, regs[r]);
    }
}

void vmm_music_stop(void)
{
    if (!s_on) return;
    s_on = 0;
    s_bt = 0;
    silence();
}

/* ── THE START-UP VOICE: pitrexSample.raw at the card's top, what the baremetal tree's loader
 * says when it starts (loaderMain.c, loadAndPlayRAW). Not through the PSG: each byte goes to
 * the DAC on port A with the analog mux routed to the sound amplifier, at the rate the loader
 * plays it — samples.c, v_playDirectSampleAll, the way it does it. That holds the bus for the
 * whole sample (about two seconds) with nothing drawn, so it happens once at power-on, before
 * core 1 takes the bus (uvm2_pitrex_before_core1). ── */
#define GREETING_FILE      "/pitrexSample.raw"
#define GREETING_RATE_HZ   15000u               /* loaderMain.c: v_playDirectSampleAll(.., 15000) */
#define GREETING_MAX_BYTES (256u * 1024u)
#define PB_MUX_TO_SOUND    (UVM2_PB_RAMP_OFF | UVM2_PB_MUX_SEL0 | UVM2_PB_MUX_SEL1)  /* mux on, channel 3 */
#define PB_MUX_TO_Z        (UVM2_PB_RAMP_OFF | UVM2_MUX_Z)

void vmm_greeting(void)
{
    FIL f;
    UINT got = 0;
    if (f_open(&f, GREETING_FILE, FA_READ) != FR_OK) return;
    const uint32_t size = (uint32_t)f_size(&f);
    uint8_t *raw = size && size <= GREETING_MAX_BYTES ? malloc(size) : 0;
    if (raw && f_read(&f, raw, size, &got) != FR_OK) got = 0;
    f_close(&f);
    if (!raw || got != size) { free(raw); return; }

    uvm2_via_write(UVM2_VIA_DDRA, 0xFF);
    uvm2_via_write(UVM2_VIA_PORTA, 0);              /* the beam dark while the mux is ours */
    uvm2_via_write(UVM2_VIA_PORTB, PB_MUX_TO_Z);
    uvm2_via_write(UVM2_VIA_PORTB, PB_MUX_TO_SOUND);
    const uint32_t t0 = uvm2_now_us();
    for (uint32_t i = 0; i < size; i++) {
        uvm2_via_write(UVM2_VIA_PORTA, raw[i]);
        const uint32_t due = (uint32_t)((uint64_t)(i + 1u) * US_PER_SECOND / GREETING_RATE_HZ);
        while ((uint32_t)(uvm2_now_us() - t0) < due) { }
    }
    uvm2_via_write(UVM2_VIA_PORTA, 0);
    uvm2_via_write(UVM2_VIA_PORTB, UVM2_PB_IDLE);
    free(raw);
}
