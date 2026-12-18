"""The sweep before and after the codec (build/sweep.raw, build/back.raw): the signal-to-noise
ratio at the delay where they line up best. The first check of sbc.c gave 65.6 dB at 73."""
import math, struct
a = open("sweep.raw", "rb").read(); b = open("back.raw", "rb").read()
a = struct.unpack("<%dh" % (len(a) // 2), a); b = struct.unpack("<%dh" % (len(b) // 2), b)
best = max((10 * math.log10(sum(x * x for x in a[1000:20000]) / max(1, sum((a[i] - b[i + d]) ** 2 for i in range(1000, 20000)))), d) for d in range(200))
print("SNR %.1f dB at a delay of %d samples" % best)
