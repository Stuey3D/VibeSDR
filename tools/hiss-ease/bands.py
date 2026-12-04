#!/usr/bin/env python3
"""bands.py — band energies of hiss-ease replay WAVs (tool-hiss-replay). Silent: reads files only.
   bands.py prefix [from_s to_s]  → per variant: speech 300–1500 Hz, presence 1.5–2.5 kHz, hiss 2.5–4.5 kHz (dB, mean
   power), and the hiss − speech difference; plus the same in the quietest 20 % of 50 ms frames (the gaps)."""
import sys, wave, numpy as np
def load(p):
    w = wave.open(p); n = w.getnframes(); x = np.frombuffer(w.readframes(n), dtype='<i2').astype(np.float64) / 32768
    return x, w.getframerate()
def bands(x, fs, lo=None, hi=None):
    if lo is not None: x = x[int(lo*fs):int(hi*fs)]
    N = 2400; fr = len(x)//N; X = x[:fr*N].reshape(fr, N) * np.hanning(N)
    P = np.abs(np.fft.rfft(X, axis=1))**2; f = np.fft.rfftfreq(N, 1/fs)
    def b(a, b_, rows=slice(None)): return 10*np.log10(P[rows][:, (f>=a)&(f<b_)].mean() + 1e-30)
    tot = P[:, (f>=300)&(f<4500)].sum(1); q = tot <= np.quantile(tot, 0.2)
    return dict(speech=b(300,1500), pres=b(1500,2500), hiss=b(2500,4500), gapHiss=b(2500,4500,q), gapSpeech=b(300,1500,q))
if __name__ == '__main__':
    pre = sys.argv[1]; lo = float(sys.argv[2]) if len(sys.argv) > 3 else None; hi = float(sys.argv[3]) if len(sys.argv) > 3 else None
    for v in ['raw', 'ease', 'nr', 'ease_nr', 'nr_ease']:
        try: x, fs = load(f'{pre}_{v}.wav')
        except FileNotFoundError: continue
        d = bands(x, fs, lo, hi)
        print(f'{v:8s} speech {d["speech"]:6.1f}  1.5-2.5k {d["pres"]:6.1f}  hiss {d["hiss"]:6.1f}  hiss-speech {d["hiss"]-d["speech"]:6.1f}   gaps: hiss {d["gapHiss"]:6.1f} speech {d["gapSpeech"]:6.1f}')
