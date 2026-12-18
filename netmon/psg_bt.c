/* psg_bt.c — the AY-3-8912 of the console, synthesised from its registers into the resident
 * monitor's sound ring (uvm2_pitrex_sound.h): for programs whose sound is the PSG itself and not
 * samples (the menu's tune; Malban's emulators, ../ports/malban_vecx/radios.c). The caller keeps
 * the console's own chip quiet meanwhile. Checked by its numbers on the Mac: a period of 213 is
 * 440 Hz, an envelope triangle of 1024 is 2.86 Hz. */
#include <stdint.h>
#include "uvm2_pitrex_sound.h"
#include "psg_bt.h"

uint32_t uvm2_now_us(void);
enum {
    PSG_HZ = 1500000,           /* the console's: its PSG runs on E */
    OUT_HZ = PSG_BT_HZ,
    AHEAD = OUT_HZ / 10,        /* how far ahead of the speaker to write (uvm2_jack_pitrex.c's) */
    STEP = (int)(((int64_t)PSG_HZ << 8) / (8 * OUT_HZ)),         /* a square's half is 8 E cycles a count: so many counts a sample, in 256ths */
    BEAT_STALL_US = 500000,
    VOL_A = 8, ENV_SHAPE = 13, REGS = 14
};
static const uint16_t level[32] = { 0, 23, 27, 33, 39, 46, 55, 65, 77, 92, 109, 129, 154, 183, 217, 258,
                                    307, 365, 434, 516, 613, 728, 865, 1029, 1223, 1453, 1727, 2052, 2439, 2899, 3446, 4095 };   /* e8910.c's */

static uint8_t s_reg[REGS];
static struct { int at, attack, hold, alternate, holding; } s_env;

int psg_bt_on(void)
{
    static uint32_t beat, beat_us;
    struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    if (p->magic != UVM2_PITREX_SOUND_MAGIC || !p->on) { beat_us = 0; return 0; }
    const uint32_t now = uvm2_now_us();
    if (!beat_us || p->beat != beat) { beat = p->beat; beat_us = now | 1u; return 1; }
    return (uint32_t)(now - beat_us) < BEAT_STALL_US;
}
uint8_t psg_bt_reg(int reg) { return s_reg[reg]; }
void psg_bt_write(int reg, uint8_t v)
{
    if (reg < 0 || reg >= REGS) return;
    s_reg[reg] = v;
    if (reg != ENV_SHAPE) return;
    /* a write starts the envelope again: continue (8), attack (4), alternate (2), hold (1);
     * without "continue" it ends at 0, whichever way it went */
    s_env.attack = v & 4 ? 31 : 0;
    s_env.hold = v & 8 ? v & 1 : 1;
    s_env.alternate = v & 8 ? v & 2 : s_env.attack;
    s_env.at = 31;
    s_env.holding = 0;
}
int psg_bt_space(void)
{
    const struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    const uint32_t fill = (p->w - p->r) / 2u;
    return fill >= AHEAD ? 0 : (int)(AHEAD - fill);
}
void psg_bt_render(int samples)
{
    static int32_t cnt[3], cnt_n, cnt_e;
    static uint32_t out, rng = 1, noise;
    static int32_t lp;
    struct uvm2_pitrex_sound *p = UVM2_PITREX_SOUND;
    const uint8_t *r = s_reg;
    uint32_t w = p->w;
    if (w - p->r + 2u * (uint32_t)samples > UVM2_PITREX_SOUND_RING) return;
    p->hz = OUT_HZ; p->channels = 2;
    int32_t per[3];
    for (int c = 0; c < 3; c++) { per[c] = (r[2 * c] | (r[2 * c + 1] & 15) << 8) << 8; if (!per[c]) per[c] = 1 << 8; }
    const int32_t per_n = (r[6] & 31 ? r[6] & 31 : 1) << 9;                      /* (the noise generator's own divider by two) */
    const int32_t env = r[11] | r[12] << 8, per_e = (env ? env : 1) << 8;        /* 32 steps where the chip has 16 */
    while (samples-- > 0) {
        uint32_t high[3];
        for (int c = 0; c < 3; c++) {                   /* how much of this sample the square is high, in STEPs: no whistles on the high notes */
            int32_t left = STEP, up = 0;
            if (per[c] < STEP) { high[c] = STEP / 2; continue; }
            if (cnt[c] > per[c]) cnt[c] = per[c];
            while (left) {
                const int32_t k = cnt[c] < left ? cnt[c] : left;
                if (out >> c & 1) up += k;
                cnt[c] -= k; left -= k;
                if (cnt[c] <= 0) { cnt[c] = per[c]; out ^= 1u << c; }
            }
            high[c] = (uint32_t)up;
        }
        for (cnt_n -= STEP; cnt_n <= 0; cnt_n += per_n) { rng = rng >> 1 | ((rng ^ rng >> 3) & 1u) << 16; noise = rng & 1u; }
        if (!s_env.holding)
            for (cnt_e -= STEP; cnt_e <= 0; cnt_e += per_e)
                if (--s_env.at < 0) {
                    if (s_env.hold) { if (s_env.alternate) s_env.attack ^= 31; s_env.holding = 1; s_env.at = 0; break; }
                    if (s_env.alternate) s_env.attack ^= 31;
                    s_env.at = 31;
                }
        const uint32_t e = level[(s_env.at ^ s_env.attack) & 31];
        int32_t mix = 0;
        for (int c = 0; c < 3; c++) {
            const uint8_t v = r[VOL_A + c];
            const uint32_t vol = v & 16 ? e : v & 15 ? level[(v & 15) * 2 + 1] : 0u;
            const uint32_t tone = r[7] >> c & 1 ? STEP : high[c];
            if ((r[7] >> (3 + c) & 1) || noise) mix += (int32_t)(vol * tone / STEP);
        }
        mix *= 2;                                       /* three voices at 4095: under 25000 */
        lp += (mix - (lp >> 8));                        /* the level it sits at, out of it: 256 samples */
        const int16_t s = (int16_t)(mix - (lp >> 8));
        p->pcm[w++ & (UVM2_PITREX_SOUND_RING - 1u)] = s;
        p->pcm[w++ & (UVM2_PITREX_SOUND_RING - 1u)] = s;
    }
    p->w = w;
}
