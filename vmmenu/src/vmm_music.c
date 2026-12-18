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
 * Ticks follow the time, not the frame count: a menu frame is not the file's 20 ms.
 *
 * OR A RECORDING: menu.pcm at the card's top (music/recording.py makes one), if it is there and
 * Settings > Sound does not say otherwise. It goes to the SDK's sound output (uvm2_jack.h), which
 * here is the console's speaker through the PSG's volume, or the Bluetooth one. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "uvm2_bus.h"
#include "uvm2_input.h"
#include "baremetal/ff.h"
#include "vmm_music.h"
#include "psg_bt.h"
#include "uvm2_jack.h"
#include "uvm2_sd.h"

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
static int      s_on;                      /* the chip's tune is playing */
static void recording_frame(void);
static void recording_stop(void);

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

static int chip_start(void)
{
    if (s_on) return 1;
    if (!s_frames && !load()) return 0;
    memset(s_last, 0xFF, sizeof s_last);           /* nothing written yet: every register goes */
    s_start_us = uvm2_now_us();
    s_played = 0;
    s_on = 1;
    return 1;
}

void vmm_music_frame(void)
{
    recording_frame();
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
    recording_stop();
    if (!s_on) return;
    s_on = 0;
    s_bt = 0;
    silence();
}

/* ── THE RECORDING: "RJMU" | u32 samples | u32 hz | u32 loop sample | ... to 32 bytes, then 4-bit
 * IMA ADPCM, low nibble first, from predictor 0 and step index 0: the format the SDK's jukebox
 * plays. Here it always loops from the top, where the decoder's state is known.
 * READ A PIECE A FRAME, while it already plays: half a megabyte read at once would hold the menu
 * each time it starts. A frame uses about 220 bytes of it. ── */
#define REC_FILE      "/menu.pcm"
#define REC_HEADER    32u
#define REC_MAX_BYTES (4u * 1024u * 1024u)     /* six minutes at 22050 */
#define REC_PIECE     (16u * 1024u)
#define REC_CHUNK     256                      /* samples rendered at a time */
static uint8_t *s_rec;                         /* the data; kept once read */
static uint32_t s_rec_bytes, s_rec_got, s_rec_samples, s_rec_hz;
static FIL      s_rec_file;
static int      s_rec_open, s_rec_on;
static uint32_t s_rec_at, s_rec_frac;          /* the next sample to decode; how far between the last two, /65536 */
static int32_t  s_pred, s_index, s_was, s_is;

static const int16_t ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767 };
static const int8_t ima_index[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

static uint32_t le32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void rec_close(void) { if (s_rec_open) f_close(&s_rec_file); s_rec_open = 0; }
/* the next piece of the file; a file that does not read ends the recording where it got to */
static void rec_read(void)
{
    if (!s_rec_open) return;
    const uint32_t left = s_rec_bytes - s_rec_got;
    UINT got = 0;
    if (left && (f_read(&s_rec_file, s_rec + s_rec_got, left < REC_PIECE ? left : REC_PIECE, &got) != FR_OK || !got)) {
        s_rec_bytes = s_rec_got;
        if (s_rec_samples > s_rec_got * 2u) s_rec_samples = s_rec_got * 2u;
    }
    s_rec_got += got;
    if (s_rec_got >= s_rec_bytes) rec_close();
}
static int rec_load(void)
{
    uint8_t head[REC_HEADER];
    UINT got = 0;
    if (s_rec) return s_rec_samples != 0;
    if (f_open(&s_rec_file, REC_FILE, FA_READ) != FR_OK) return 0;
    s_rec_open = 1;
    const uint32_t size = (uint32_t)f_size(&s_rec_file);
    if (size > REC_HEADER && size <= REC_MAX_BYTES && f_read(&s_rec_file, head, REC_HEADER, &got) == FR_OK
        && got == REC_HEADER && memcmp(head, "RJMU", 4) == 0) {
        s_rec_bytes = size - REC_HEADER;
        s_rec_samples = le32(head + 4);
        s_rec_hz = le32(head + 8);
        if (s_rec_samples > s_rec_bytes * 2u) s_rec_samples = s_rec_bytes * 2u;
        if (s_rec_samples && s_rec_hz && s_rec_hz <= UVM2_JACK_RATE) s_rec = malloc(s_rec_bytes);
    }
    if (!s_rec) { rec_close(); return 0; }
    s_rec_got = 0;
    rec_read();
    return s_rec_samples != 0;
}
static void rec_top(void) { s_rec_at = 0; s_pred = s_index = 0; }
static int32_t rec_next(void)
{
    if (s_rec_at >= s_rec_samples) rec_top();
    if (s_rec_at / 2u >= s_rec_got) return 0;          /* not read yet: silence, and it waits there */
    const uint32_t code = s_rec[s_rec_at / 2u] >> (s_rec_at & 1u ? 4 : 0) & 15u;
    const int32_t st = ima_step[s_index];
    int32_t d = st >> 3;
    if (code & 4u) d += st;
    if (code & 2u) d += st >> 1;
    if (code & 1u) d += st >> 2;
    s_pred += code & 8u ? -d : d;
    if (s_pred > 32767) s_pred = 32767;
    if (s_pred < -32768) s_pred = -32768;
    s_index += ima_index[code & 7u];
    if (s_index < 0) s_index = 0;
    if (s_index > 88) s_index = 88;
    s_rec_at++;
    return s_pred;
}
static int recording_start(void)
{
    if (s_rec_on) return 1;
    if (!rec_load()) return 0;
    silence();                                 /* the chip's voices, before its volume is the output */
    if (!uvm2_jack_set(1)) return 0;
    rec_top();
    s_was = s_is = 0;
    s_rec_frac = 0;
    s_rec_on = 1;
    return 1;
}
static void recording_stop(void)
{
    if (!s_rec_on) return;
    s_rec_on = 0;
    uvm2_jack_set(0);
    silence();
}
static void recording_frame(void)
{
    int16_t out[REC_CHUNK];
    rec_read();
    if (!s_rec_on) return;
    const uint32_t step = (uint32_t)(((uint64_t)s_rec_hz << 16) / UVM2_JACK_RATE);
    for (int room = uvm2_jack_space(); room > 0; ) {
        const int n = room < REC_CHUNK ? room : REC_CHUNK;
        for (int i = 0; i < n; i++) {
            out[i] = (int16_t)(s_was + (int32_t)(((int64_t)(s_is - s_was) * s_rec_frac) >> 16));
            s_rec_frac += step;
            if (s_rec_frac >> 16) { s_rec_frac &= 0xFFFFu; s_was = s_is; s_is = rec_next(); }
        }
        uvm2_jack_write(out, n);
        room -= n;
    }
}

/* ── WHICH, AND WHETHER: config/sound.cfg, "music=off", "chip" or "recording", and "voice=off" or
 * "on" for the start-up one. Without the file: the recording if the card has one, else the chip's
 * tune, and the voice on. ── */
#define SOUND_CFG "config/sound.cfg"
static const char *const music_names[] = { "off", "chip", "recording" };
static int s_choice = -1, s_voice = 1;
static int exists(const char *path) { FILINFO info; return f_stat(path, &info) == FR_OK; }
int vmm_music_has(int which)
{
    return which == VMM_MUSIC_RECORDING ? exists(REC_FILE) : which == VMM_MUSIC_CHIP ? exists(MUSIC_FILE) : 1;
}
static void choice_read(void)
{
    char text[65] = { 0 };
    FIL f;
    UINT got = 0;
    if (s_choice >= 0) return;
    if (f_open(&f, SOUND_CFG, FA_READ) == FR_OK) {
        if (f_read(&f, text, sizeof text - 1u, &got) != FR_OK) text[0] = 0;
        f_close(&f);
    }
    s_voice = strstr(text, "voice=off") == 0;
    s_choice = vmm_music_has(VMM_MUSIC_RECORDING) ? VMM_MUSIC_RECORDING : VMM_MUSIC_CHIP;
    for (int i = 0; i < 3; i++) {
        char line[24] = "music=";
        strcat(line, music_names[i]);
        if (strstr(text, line)) s_choice = i;
    }
}
static int choice_write(void)
{
    char text[64] = "music=";
    strcat(strcat(text, music_names[s_choice]), s_voice ? "\nvoice=on\n" : "\nvoice=off\n");
    return uvm2_sd_write(SOUND_CFG, (const unsigned char *)text, (uint32_t)strlen(text));
}
int vmm_music_choice(void) { choice_read(); return s_choice; }
int vmm_voice(void)        { choice_read(); return s_voice; }
int vmm_music_choose(int which)
{
    choice_read();
    s_choice = which;
    vmm_music_stop();
    vmm_music_start();
    return choice_write();
}
int vmm_voice_set(int on) { choice_read(); s_voice = on != 0; return choice_write(); }

void vmm_music_start(void)
{
    choice_read();
    if (s_choice == VMM_MUSIC_OFF) return;
    /* (the recording chosen, and gone from the card since: the chip's) */
    if (s_choice == VMM_MUSIC_RECORDING && recording_start()) return;
    chip_start();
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
    if (!vmm_voice()) return;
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
