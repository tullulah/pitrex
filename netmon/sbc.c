/* sbc.c — an SBC encoder, the codec every Bluetooth audio device must take (A2DP
 * specification, section 12). One channel, 8 subbands, 16 blocks, loudness allocation:
 * 128 samples in, one frame of 8 + 2 * bitpool bytes out.
 *
 * Written from the specification's own steps (analysis filter, scale factors, bit
 * allocation, quantisation), in floating point. `make sbc-check` in this folder encodes a
 * sweep on the host and has ffmpeg's decoder say how close it comes back.
 */
#include <stdint.h>
#include <string.h>
#include "sbc.h"

/* The prototype filter (the specification's table Proto_8_80). */
static const float proto8[80] = {
    0.00000000e+00f, 1.56575398e-04f, 3.43256425e-04f, 5.54620202e-04f,
    8.23919506e-04f, 1.13992507e-03f, 1.47640169e-03f, 1.78371725e-03f,
    2.01182542e-03f, 2.10371989e-03f, 1.99454554e-03f, 1.61656283e-03f,
    9.02154502e-04f, -1.78805361e-04f, -1.64973098e-03f, -3.49717454e-03f,
    5.65949473e-03f, 8.02941163e-03f, 1.04584443e-02f, 1.27472335e-02f,
    1.46525263e-02f, 1.59045603e-02f, 1.62208471e-02f, 1.53184106e-02f,
    1.29371806e-02f, 8.85757540e-03f, 2.92408442e-03f, -4.91578024e-03f,
    -1.46404076e-02f, -2.61098752e-02f, -3.90751381e-02f, -5.31873032e-02f,
    6.79989431e-02f, 8.29847578e-02f, 9.75753918e-02f, 1.11196689e-01f,
    1.23264548e-01f, 1.33264415e-01f, 1.40753505e-01f, 1.45389847e-01f,
    1.46955068e-01f, 1.45389847e-01f, 1.40753505e-01f, 1.33264415e-01f,
    1.23264548e-01f, 1.11196689e-01f, 9.75753918e-02f, 8.29847578e-02f,
    -6.79989431e-02f, -5.31873032e-02f, -3.90751381e-02f, -2.61098752e-02f,
    -1.46404076e-02f, -4.91578024e-03f, 2.92408442e-03f, 8.85757540e-03f,
    1.29371806e-02f, 1.53184106e-02f, 1.62208471e-02f, 1.59045603e-02f,
    1.46525263e-02f, 1.27472335e-02f, 1.04584443e-02f, 8.02941163e-03f,
    -5.65949473e-03f, -3.49717454e-03f, -1.64973098e-03f, -1.78805361e-04f,
    9.02154502e-04f, 1.61656283e-03f, 1.99454554e-03f, 2.10371989e-03f,
    2.01182542e-03f, 1.78371725e-03f, 1.47640169e-03f, 1.13992507e-03f,
    8.23919506e-04f, 5.54620202e-04f, 3.43256425e-04f, 1.56575398e-04f,
};
/* cos((i + 0.5) * (k - 4) * pi / 8): the matrix that turns the 16 folded values into 8 subbands */
static float s_cos[8][16];
/* the loudness offsets (the specification's appendix B), by sampling frequency and subband */
static const int8_t offset8[4][8] = {
    { -2, 0, 0, 0, 0, 0, 0, 1 }, { -3, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 },
};
enum { SUBBANDS = 8, BLOCKS = SBC_BLOCKS, SYNC = 0x9C };

/* cos by its series, the argument brought into [-pi, pi]: no libm in the monitor */
static float cosine(float x)
{
    const float pi = 3.14159265358979f;
    while (x > pi) x -= 2 * pi;
    while (x < -pi) x += 2 * pi;
    const float x2 = x * x;
    float term = 1, sum = 1;
    for (int k = 1; k <= 10; k++) { term *= -x2 / (float)((2 * k - 1) * (2 * k)); sum += term; }
    return sum;
}

void sbc_init(struct sbc *s, int frequency, int channels, int bitpool)
{
    memset(s, 0, sizeof *s);
    s->frequency = frequency;
    s->channels = channels == 2 ? 2 : 1;
    s->bitpool = bitpool;
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 16; k++) s_cos[i][k] = cosine(((float)i + 0.5f) * (float)(k - 4) * 3.14159265358979f / 8.0f);
}

int sbc_frame_bytes(const struct sbc *s) { return 4 + SUBBANDS * s->channels / 2 + (BLOCKS * s->bitpool + 7) / 8; }

static uint8_t crc8(uint8_t crc, unsigned bits, int n)
{
    for (int i = n - 1; i >= 0; i--) {
        const unsigned top = (crc >> 7) ^ (bits >> i & 1u);
        crc = (uint8_t)(crc << 1);
        if (top) crc ^= 0x1D;
    }
    return crc;
}

int sbc_encode(struct sbc *s, const int16_t *pcm, uint8_t *out)
{
    static float sb[2][BLOCKS][SUBBANDS];
    int scf[2][SUBBANDS], bitneed[2][SUBBANDS], bits[2][SUBBANDS];
    const int chans = s->channels;

    /* the analysis filter, block by block, each side on its own */
    for (int ch = 0; ch < chans; ch++) {
        float *x = s->x[ch];
        for (int b = 0; b < BLOCKS; b++) {
            float y[16];
            memmove(x + 8, x, 72 * sizeof *x);
            for (int i = 0; i < 8; i++) x[7 - i] = (float)pcm[(b * 8 + i) * chans + ch];
            for (int i = 0; i < 16; i++) {
                float sum = 0;
                for (int k = 0; k < 5; k++) sum += proto8[i + 16 * k] * x[i + 16 * k];
                y[i] = sum;
            }
            for (int i = 0; i < 8; i++) {
                float sum = 0;
                for (int k = 0; k < 16; k++) sum += s_cos[i][k] * y[k];
                sb[ch][b][i] = sum;
            }
        }
    }
    /* each subband's scale factor: the smallest that holds its largest value */
    for (int ch = 0; ch < chans; ch++)
        for (int i = 0; i < SUBBANDS; i++) {
            float max = 0;
            for (int b = 0; b < BLOCKS; b++) { const float v = sb[ch][b][i] < 0 ? -sb[ch][b][i] : sb[ch][b][i]; if (v > max) max = v; }
            scf[ch][i] = 0;
            while (scf[ch][i] < 15 && max >= (float)(2 << scf[ch][i])) scf[ch][i]++;
        }
    /* the bits each subband gets (12.6.3, loudness): one pool, shared by both sides when there are two */
    int max_need = -100;
    for (int ch = 0; ch < chans; ch++)
        for (int i = 0; i < SUBBANDS; i++) {
            if (scf[ch][i] == 0) bitneed[ch][i] = -5;
            else {
                const int loud = scf[ch][i] - offset8[s->frequency][i];
                bitneed[ch][i] = loud > 0 ? loud / 2 : loud;
            }
            if (bitneed[ch][i] > max_need) max_need = bitneed[ch][i];
        }
    int bitcount = 0, slicecount = 0, bitslice = max_need + 1;
    do {
        bitslice--;
        bitcount += slicecount;
        slicecount = 0;
        for (int ch = 0; ch < chans; ch++)
            for (int i = 0; i < SUBBANDS; i++) {
                if (bitneed[ch][i] > bitslice + 1 && bitneed[ch][i] < bitslice + 16) slicecount++;
                else if (bitneed[ch][i] == bitslice + 1) slicecount += 2;
            }
    } while (bitcount + slicecount < s->bitpool);
    if (bitcount + slicecount == s->bitpool) { bitcount += slicecount; bitslice--; }
    for (int ch = 0; ch < chans; ch++)
        for (int i = 0; i < SUBBANDS; i++) {
            if (bitneed[ch][i] < bitslice + 2) bits[ch][i] = 0;
            else { bits[ch][i] = bitneed[ch][i] - bitslice; if (bits[ch][i] > 16) bits[ch][i] = 16; }
        }
    /* (what is left over goes a subband at a time, the left side's and then the right's) */
    for (int i = 0; bitcount < s->bitpool && i < SUBBANDS; i++)
        for (int ch = 0; ch < chans && bitcount < s->bitpool; ch++) {
            if (bits[ch][i] >= 2 && bits[ch][i] < 16) { bits[ch][i]++; bitcount++; }
            else if (bitneed[ch][i] == bitslice + 1 && s->bitpool > bitcount + 1) { bits[ch][i] = 2; bitcount += 2; }
        }
    for (int i = 0; bitcount < s->bitpool && i < SUBBANDS; i++)
        for (int ch = 0; ch < chans && bitcount < s->bitpool; ch++)
            if (bits[ch][i] < 16) { bits[ch][i]++; bitcount++; }

    /* the frame */
    const int bytes = sbc_frame_bytes(s);
    memset(out, 0, (size_t)bytes);
    out[0] = SYNC;
    out[1] = (uint8_t)(s->frequency << 6 | 3 << 4 | (chans == 2 ? 2 : 0) << 2 | 0 << 1 | 1);    /* 16 blocks, mono or stereo, loudness, 8 subbands */
    out[2] = (uint8_t)s->bitpool;
    uint8_t crc = crc8(crc8(0x0F, out[1], 8), out[2], 8);
    int at = 32;                                        /* in bits */
#define PUT(value, n) do { for (int q_ = (n) - 1; q_ >= 0; q_--, at++) if ((value) >> q_ & 1u) out[at >> 3] |= (uint8_t)(0x80u >> (at & 7)); } while (0)
    for (int ch = 0; ch < chans; ch++)
        for (int i = 0; i < SUBBANDS; i++) { PUT((unsigned)scf[ch][i], 4); crc = crc8(crc, (unsigned)scf[ch][i], 4); }
    out[3] = crc;
    for (int b = 0; b < BLOCKS; b++)
        for (int ch = 0; ch < chans; ch++)
            for (int i = 0; i < SUBBANDS; i++) {
                if (!bits[ch][i]) continue;
                const unsigned levels = (1u << bits[ch][i]) - 1u;
                const float v = (sb[ch][b][i] / (float)(2 << scf[ch][i]) + 1.0f) * (float)levels / 2.0f;
                unsigned q = v <= 0 ? 0u : (unsigned)v;
                if (q > levels) q = levels;
                PUT(q, bits[ch][i]);
            }
#undef PUT
    return bytes;
}
