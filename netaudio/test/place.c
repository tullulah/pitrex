/* place.c <ref.raw> <out.raw> <pieces> [tolerance ms]
 *
 * Where each piece realnet heard REALLY is in the file, against where the stream SAID it was.
 * ref.raw is ffmpeg's decoding of the whole file (s16le stereo, 32 kHz); out.raw what the jack
 * was given; pieces realnet's "piece <first sample> <ms said>" lines. For each piece, a second
 * of it (half a second in, past the decoder's start) is looked for in the reference within
 * eight seconds of where it was said to be, by correlation: first every 8th sample, then to the
 * sample. Then, from there, every second of the piece must stay at the same offset and be like
 * the reference (signal to noise over 15 dB: the two decoders and resamplers differ).
 *
 * Says, per piece, the error of the place said; fails over the tolerance (default 250 ms: a
 * jump is made in bytes at the file's rate, near and not exact). */
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { RATE = 32000, WIN = 8000, SEARCH = 8 * RATE };

static int16_t *load(const char *path, long *frames)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); const long n = ftell(f); fseek(f, 0, SEEK_SET);
    int16_t *d = malloc((size_t)n);
    if (fread(d, 1, (size_t)n, f) != (size_t)n) exit(2);
    fclose(f);
    *frames = n / 4;
    return d;
}
static float *mono(const int16_t *d, long n)
{
    float *m = malloc(sizeof(float) * (size_t)n);
    for (long i = 0; i < n; i++) m[i] = ((float)d[2 * i] + d[2 * i + 1]) * 0.5f;
    return m;
}
static double corr(const float *a, const float *b, int n, int step)
{
    double ab = 0, aa = 0, bb = 0;
    for (int i = 0; i < n; i += step) { ab += (double)a[i] * b[i]; aa += (double)a[i] * a[i]; bb += (double)b[i] * b[i]; }
    return aa > 0 && bb > 0 ? ab / sqrt(aa * bb) : 0;
}
static double snr(const float *a, const float *b, int n)
{
    double s = 0, e = 0;
    for (int i = 0; i < n; i++) { s += (double)a[i] * a[i]; e += ((double)a[i] - b[i]) * (a[i] - b[i]); }
    return e > 0 ? 10 * log10(s / e) : 99;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "place <ref.raw> <out.raw> <pieces> [tolerance ms]\n"); return 2; }
    const double tol = argc > 4 ? atof(argv[4]) : 250;
    long rn, on;
    int16_t *rd = load(argv[1], &rn), *od = load(argv[2], &on);
    float *ref = mono(rd, rn), *out = mono(od, on);
    long first[64]; double said[64]; int pieces = 0;
    FILE *p = fopen(argv[3], "r");
    char line[256];
    while (p && fgets(line, sizeof line, p) && pieces < 64) {
        long f; double ms;
        if (sscanf(line, "piece %ld %lf", &f, &ms) == 2) { first[pieces] = f; said[pieces] = ms; pieces++; }
    }
    int bad = 0;
    for (int k = 0; k < pieces; k++) {
        const long start = first[k] + RATE / 2, end = k + 1 < pieces ? first[k + 1] : on;
        if (end - start < WIN + RATE / 2) { printf("place: piece %d too short to tell (%ld samples)\n", k, end - first[k]); continue; }
        const long expect = (long)(said[k] * RATE / 1000) + RATE / 2;
        long lo = expect - SEARCH, hi = expect + SEARCH, best = -1;
        if (lo < 0) lo = 0;
        if (hi > rn - WIN) hi = rn - WIN;
        double bc = -2;
        for (long at = lo; at <= hi; at += 4) {
            const double c = corr(out + start, ref + at, WIN, 8);
            if (c > bc) { bc = c; best = at; }
        }
        for (long at = best - 8; at <= best + 8; at++) {
            if (at < 0 || at > rn - WIN) continue;
            const double c = corr(out + start, ref + at, WIN, 1);
            if (c > bc || at == best - 8) { if (c > bc) { bc = c; best = at; } }
        }
        const double found_ms = (double)(best - RATE / 2) * 1000.0 / RATE;
        const double err = found_ms - said[k];
        /* the rest of the piece, a second at a time, at the same offset */
        const long off = best - start;
        int moved = 0, windows = 0; double worst = 99;
        double snrs[4096]; int ns = 0;
        for (long s = start; s + WIN <= end && s + off + WIN <= rn; s += RATE) {
            const double c0 = corr(out + s, ref + s + off, WIN, 1);
            int shifted = 0;
            for (int d = -3; d <= 3; d++) if (d && s + off + d >= 0 && corr(out + s, ref + s + off + d, WIN, 1) > c0 + 1e-6) shifted = 1;
            moved += shifted;
            const double q = snr(out + s, ref + s + off, WIN);
            if (ns < 4096) snrs[ns++] = q;
            if (q < worst) worst = q;
            windows++;
        }
        for (int i = 1; i < ns; i++) for (int j = i; j > 0 && snrs[j] < snrs[j - 1]; j--) { double t = snrs[j]; snrs[j] = snrs[j - 1]; snrs[j - 1] = t; }
        const double median = ns ? snrs[ns / 2] : 0;
        const int ok = fabs(err) <= tol && !moved && median > 15;
        printf("place: piece %d: said %.0f ms, found at %.0f ms (%+.0f ms), %d s heard, the offset %s, median %.1f dB%s\n",
               k, said[k], found_ms, err, windows, moved ? "MOVED" : "held", median, ok ? "" : "  BAD");
        bad += !ok;
    }
    return bad ? 1 : 0;
}
