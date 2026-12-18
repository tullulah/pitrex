/* sbc.h — see sbc.c. */
#ifndef SBC_H
#define SBC_H
#include <stdint.h>
#define SBC_BLOCKS  16
#define SBC_SAMPLES (SBC_BLOCKS * 8)        /* a frame's worth, one channel */
enum { SBC_16000 = 0, SBC_32000, SBC_44100, SBC_48000 };
/* channels: 1, or 2 (SBC's "stereo" mode: one pool of bits for both sides; pcm then goes left, right, left...) */
struct sbc { int frequency, channels, bitpool; float x[2][80]; };
void sbc_init(struct sbc *s, int frequency, int channels, int bitpool);
int  sbc_frame_bytes(const struct sbc *s);
/* SBC_SAMPLES samples in, one frame out (sbc_frame_bytes of it, returned). */
int  sbc_encode(struct sbc *s, const int16_t *pcm, uint8_t *out);
#endif
