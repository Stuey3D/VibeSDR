#!/usr/bin/env python3
"""iq2audio.py IN.cf32 CENTRE_HZ DIAL_HZ OUT.f32 — 48 kHz complex IQ → USB audio 12 kHz float (50–4,000 Hz), no clock moved.
12-20: the same samples UberSDR's decoder had (its own --record), for our decoder. FIR delay removed: audio n = IQ 4n."""
import sys, numpy as np
src, c, dial, out = sys.argv[1], float(sys.argv[2]), float(sys.argv[3]), sys.argv[4]
R = 48000; x = np.memmap(src, np.complex64, 'r'); x = x[:len(x) // 4 * 4]
nt = 801; n = np.arange(nt) - (nt - 1) / 2
h = np.sinc(2 * 2100 / R * n) * np.kaiser(nt, 8); h /= h.sum()
N = 1 << 17; B = (N - nt + 1) // 4 * 4; H = np.fft.fft(h, N); d = (nt - 1) // 2
f = dial + 2000 - c; o = []
for i in range(0, len(x), B):
    a = i + d - (nt - 1); b = i + d + B                     # y[k] = Σ h[j] x[k + d − j], k = i … i + B − 1
    s = np.zeros(b - a, np.complex64); lo, hi = max(a, 0), min(b, len(x))
    s[lo - a:hi - a] = x[lo:hi]
    s = s * np.exp(-2j * np.pi * np.mod(np.arange(a, b) * (f / R), 1))
    y = np.fft.ifft(np.fft.fft(s, N) * H)[nt - 1:nt - 1 + B][:min(B, len(x) - i)][::4]
    m = i // 4 + np.arange(len(y))
    o.append(np.real(y * np.exp(2j * np.pi * np.mod(m * (2000 / 12000), 1))).astype(np.float32))
o = np.concatenate(o); o /= max(np.percentile(np.abs(o), 99.99), 1e-12) * 1.5
o.tofile(out); print(len(o) / 12000, 's')
