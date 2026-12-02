#!/usr/bin/env python3
"""wefax_synth.py — radiofax audio from a picture, with the impairments of a real HF path (clean-room, 2026-12-02).

Built from the published transmission format (WMO-No. 386 radio-facsimile attachment; NWS radiofax schedule notes):
FM subcarrier, black 1500 Hz / white 2300 Hz; START = black/white alternating at 300 Hz; PHASING = black lines with a
white pulse 5 % of a line wide; the picture; STOP = black/white at 450 Hz, then black. The picture's pixel 0 is sent at
the phasing pulse's CENTRE (the convention vibeserver/test-wefax-phasing.cpp checks), so a correctly phased decode puts
the truth's column 0 at column 0.

  wefax_synth.py truth.png out.wav [--lines 300] [--lpm 120] [--snr 99] [--fade 0] [--mistune 0] [--ppm 0]
                 [--pulse 0.37] [--lead 4] [--seed 1] [--rate 48000]

  --snr      SNR in 2500 Hz (signal power against SSB-passband noise, 300-2700 Hz), dB; 99 = no noise
  --fade     flat Rayleigh-like fading: the fade rate in Hz (0 = none); depth is the full Rayleigh distribution
  --mistune  the whole signal shifted by this many Hz (a dial off by that much)
  --ppm      transmitter/receiver clock disagreement: the line runs this many ppm long (the picture leans)
Writes mono 16-bit WAV. numpy + Pillow only.
"""
import argparse
import wave

import numpy as np
from PIL import Image


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('truth'); ap.add_argument('out')
    ap.add_argument('--lines', type=int, default=300)
    ap.add_argument('--lpm', type=int, default=120)
    ap.add_argument('--snr', type=float, default=99)
    ap.add_argument('--fade', type=float, default=0)
    ap.add_argument('--mistune', type=float, default=0)
    ap.add_argument('--ppm', type=float, default=0)
    ap.add_argument('--pulse', type=float, default=0.37)
    ap.add_argument('--lead', type=float, default=4)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--rate', type=int, default=48000)
    ap.add_argument('--width', type=int, default=1809)
    ap.add_argument('--no-tones', action='store_true', help='no start tone and no phasing (a chart joined part-way)')
    a = ap.parse_args()
    rng = np.random.default_rng(a.seed)
    fs = a.rate
    T = 60.0 / a.lpm * (1 + a.ppm * 1e-6)          # the transmitter's line, in receiver seconds
    W = a.width
    im = Image.open(a.truth).convert('L')
    if im.width != W:
        im = im.resize((W, round(im.height * W / im.width)), Image.LANCZOS)
    pic = np.asarray(im, dtype=np.float64)[:a.lines] / 255.0

    parts = []
    # lead-in: receiver noise only (signal off)
    lead_n = int(a.lead * fs)
    parts.append(('off', np.zeros(lead_n)))
    if not a.no_tones:
        n = int(5.0 * fs)                           # START 5 s at 300 Hz
        t = np.arange(n) / fs
        parts.append(('on', (np.floor(t * 600.0) % 2)))
        nl = int(round(30.0 / T))                   # PHASING ~30 s
        n = int(nl * T * fs)
        t = np.arange(n) / fs
        x = (t / T) % 1.0
        d = (x - (a.pulse - 0.025)) % 1.0
        parts.append(('on', (d < 0.05).astype(np.float64)))
    # the picture: line y, pixel j at (y + pulse + j/W) * T after the phasing, interpolated linearly across pixels
    n = int(a.lines * T * fs)
    t = np.arange(n) / fs
    pos = t / T - (a.pulse if not a.no_tones else 0.0)   # line coordinate relative to the picture's pixel 0
    # the first part-line before pixel 0 of line 0 is the end of phasing's last line: black
    y = np.floor(pos).astype(np.int64)
    fx = (pos - np.floor(pos)) * W
    j0 = np.floor(fx).astype(np.int64) % W
    j1 = (j0 + 1) % W
    w1 = fx - np.floor(fx)
    yc = np.clip(y, 0, a.lines - 1)
    v = pic[yc, j0] * (1 - w1) + pic[yc, j1] * w1
    v[y < 0] = 0.0
    parts.append(('on', v))
    n = int(5.0 * fs)                               # STOP 5 s at 450 Hz, then 10 s black
    t = np.arange(n) / fs
    parts.append(('on', (np.floor(t * 900.0) % 2)))
    parts.append(('on', np.zeros(int(10.0 * fs))))
    parts.append(('off', np.zeros(int(3.0 * fs))))

    grey = np.concatenate([p[1] for p in parts])
    on = np.concatenate([np.full(len(p[1]), p[0] == 'on') for p in parts])
    f = 1500.0 + 800.0 * grey + a.mistune
    ph = 2 * np.pi * np.cumsum(f) / fs
    amp = 0.25
    sig = amp * np.cos(ph) * on
    N = len(sig)
    if a.fade > 0:
        # flat fading: |complex Gaussian| low-passed to the fade rate (made at 100 Hz, interpolated), unit mean power
        lr = 100.0
        M = int(N / fs * lr) + 2
        g = rng.normal(size=M) + 1j * rng.normal(size=M)
        G = np.fft.fft(g)
        G[np.abs(np.fft.fftfreq(M, 1 / lr)) > a.fade] = 0
        env = np.abs(np.fft.ifft(G))
        env /= np.sqrt(np.mean(env ** 2))
        sig *= np.interp(np.arange(N) / fs * lr, np.arange(M), env)
    if a.snr < 90:
        wn = rng.normal(size=N)
        Wf = np.fft.rfft(wn)
        fr = np.fft.rfftfreq(N, 1 / fs)
        Wf[(fr < 300) | (fr > 2700)] = 0
        nz = np.fft.irfft(Wf, n=N)
        nz /= np.sqrt(np.mean(nz ** 2))             # unit power over 2400 Hz
        ps = amp * amp / 2
        k = np.sqrt(ps / 10 ** (a.snr / 10) / (2500.0 / 2400.0))
        sig = sig + k * nz
    pk = np.max(np.abs(sig))
    if pk > 0.99:
        sig *= 0.99 / pk
    pcm = np.round(sig * 32767).astype('<i2')
    with wave.open(a.out, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(fs); w.writeframes(pcm.tobytes())


if __name__ == '__main__':
    main()
