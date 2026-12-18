/* sbc_check.c — `make sbc-check`: sweeps through sbc.c on the host, written as sweep.sbc and
 * sweep.raw (16-bit, 44100 Hz) for a decoder to compare. With an argument of 2: two sides, a
 * different sweep in each (stereo.sbc, stereo.raw), which also proves they are not swapped. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "sbc.h"
int main(int argc, char **argv)
{
    const int chans = argc > 1 && atoi(argv[1]) == 2 ? 2 : 1;
    struct sbc s;
    int16_t pcm[SBC_SAMPLES * 2];
    uint8_t frame[256];
    FILE *fs = fopen(chans == 2 ? "stereo.sbc" : "sweep.sbc", "wb"), *fr = fopen(chans == 2 ? "stereo.raw" : "sweep.raw", "wb");
    double phase[2] = { 0, 0 };
    sbc_init(&s, SBC_44100, chans, chans == 2 ? 35 : 31);
    for (int f = 0; f < 700; f++) {
        for (int i = 0; i < SBC_SAMPLES; i++) {
            const double t = (f * SBC_SAMPLES + i) / 44100.0;
            phase[0] += 2 * M_PI * (100.0 + 4000.0 * t) / 44100.0;
            phase[1] += 2 * M_PI * (3000.0 - 1000.0 * t) / 44100.0;
            for (int ch = 0; ch < chans; ch++) pcm[i * chans + ch] = (int16_t)(12000.0 * sin(phase[ch]));
        }
        fwrite(pcm, 2, (size_t)(SBC_SAMPLES * chans), fr);
        fwrite(frame, 1, (size_t)sbc_encode(&s, pcm, frame), fs);
    }
    fclose(fs); fclose(fr);
    return 0;
}
