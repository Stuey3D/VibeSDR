#!/usr/bin/env python3
"""offsets.py — the carrier offset of each decoded call (dscgain output on stdin), from the IQ: the FFT of the 4 s before
the call's end, the 170 Hz tone pair located by a matched pair search (±150 Hz). Prints file, t, offset Hz, pair SNR dB."""
import sys, os, numpy as np
d = sys.argv[1]
for line in sys.stdin:
    p = line.rstrip('\n').split('\t')
    if len(p) < 3: continue
    fn, at = p[0], float(p[1])
    a = int((at - 4.5) * 48000); n = 4 * 48000
    if a < 0: continue
    b = np.fromfile(os.path.join(d, fn), np.uint8, count=2 * n, offset=12 + 2 * a)
    z = (b[0::2] - 127.5) + 1j * (b[1::2] - 127.5)
    S = np.abs(np.fft.fftshift(np.fft.fft(z * np.hanning(len(z))))) ** 2
    f = np.fft.fftshift(np.fft.fftfreq(len(z), 1 / 48000))
    df = f[1] - f[0]
    sm = np.convolve(S, np.ones(int(8 / df)), 'same')     # 8 Hz smoothing
    best = None
    for off in np.arange(-150, 150.5, 0.5):
        i1 = np.argmin(abs(f - (off - 85))); i2 = np.argmin(abs(f - (off + 85)))
        v = min(sm[i1], sm[i2])
        if best is None or v > best[0]: best = (v, off)
    noise = np.median(sm[(abs(f) > 400) & (abs(f) < 2000)])
    print(f'{fn}\t{at:.1f}\t{best[1]:+.1f}\t{10*np.log10(best[0]/noise):.1f}')
