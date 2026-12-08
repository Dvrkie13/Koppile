# Copyright (c) 2026 Koppile contributors (MIT).
# level of a float stereo WAV (KOPPILE_AUDIO_WAV) per window: rms L/R, peak, clipped samples
import sys, array, math
a = array.array('f'); a.frombytes(open(sys.argv[1], 'rb').read()[44:])
n = len(a) // 2; win = int(sys.argv[2]) if len(sys.argv) > 2 else 10
print("seconds %.1f" % (n / 48000))
w = 48000 * win
for i in range(n // w):
    L = a[2*i*w:2*(i+1)*w:2]; R = a[2*i*w+1:2*(i+1)*w:2]
    rl = math.sqrt(sum(x*x for x in L) / w); rr = math.sqrt(sum(x*x for x in R) / w)
    pk = max(max(map(abs, L)), max(map(abs, R)))
    clip = sum(1 for x in L if abs(x) >= 0.999) + sum(1 for x in R if abs(x) >= 0.999)
    print("%4d-%4ds rms L %.4f R %.4f peak %.3f clipped %d" % (i*win, (i+1)*win, rl, rr, pk, clip))
