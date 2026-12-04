#!/usr/bin/env python3
"""report.py <replayDir> <outPng> <samplesDir> — the AGC New (hiss ease) evidence from replay-all.sh's output.
Silent: reads and writes files only, never plays anything.
  · the 6190 plot: display SNR (and the ease's smoothed copy) and the shelf over the whole 15 min; hiss-band and voice-band
    energy per 2 s, Old vs New; the long-term spectrum Old vs New with the shelf's response at its median cut.
  · per recording: shelf statistics and the band energies (printed — the report's table).
  · paired WAV clips (same segment, loudness-matched by RMS) named by the toggle: <name>_AGC-Old.wav / _AGC-New.wav."""
import csv, os, sys, wave
import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt

R, PNG, SAMP = sys.argv[1], sys.argv[2], sys.argv[3]
FS = 48000
BLUE, ORANGE, AQUA, GREY = '#257de0', '#f47230', '#00a888', '#666666'

def load(p):
    w = wave.open(p); x = np.frombuffer(w.readframes(w.getnframes()), '<i2').astype(np.float64) / 32768; return x
def csvcols(p):
    r = list(csv.DictReader(open(p)))
    return {k: np.array([float(x[k]) for x in r]) for k in r[0]}
def spec(x, N=4096):
    fr = len(x) // N; X = x[:fr * N].reshape(fr, N) * np.hanning(N)
    return np.fft.rfftfreq(N, 1 / FS), np.abs(np.fft.rfft(X, axis=1)) ** 2
def band_series(x, lo, hi, step=2.0):
    n = int(step * FS); out = []
    for s in range(0, len(x) - n, n):
        seg = x[s:s + n]; f = np.fft.rfftfreq(n, 1 / FS); P = np.abs(np.fft.rfft(seg * np.hanning(n))) ** 2
        out.append(10 * np.log10(P[(f >= lo) & (f < hi)].mean() + 1e-30))
    return np.array(out)
def shelf_db(fs, f0, g, f):
    A = 10 ** (g / 40); w0 = 2 * np.pi * min(f0, 0.45 * fs) / fs; cw, sw = np.cos(w0), np.sin(w0); sA = 2 * np.sqrt(A) * sw / 2 * np.sqrt(2)
    a0 = (A + 1) - (A - 1) * cw + sA
    b = np.array([A * ((A + 1) + (A - 1) * cw + sA), -2 * A * ((A - 1) + (A + 1) * cw), A * ((A + 1) + (A - 1) * cw - sA)]) / a0
    a = np.array([1, 2 * ((A - 1) - (A + 1) * cw) / a0, ((A + 1) - (A - 1) * cw - sA) / a0])
    z = np.exp(-1j * 2 * np.pi * np.asarray(f) / fs)
    return 20 * np.log10(np.abs((b[0] + b[1] * z + b[2] * z * z) / (a[0] + a[1] * z + a[2] * z * z)))

# ── the 6190 plot ──
c = csvcols(f'{R}/r6190.csv'); old = load(f'{R}/r6190_raw.wav'); new = load(f'{R}/r6190_ease.wav')
plt.rcParams.update({'font.size': 9, 'axes.edgecolor': '#bbbbbb', 'axes.labelcolor': '#191919', 'xtick.color': GREY, 'ytick.color': GREY})
fig, ax = plt.subplots(4, 1, figsize=(12, 12.5), gridspec_kw={'height_ratios': [1.1, 1, 1.1, 1.2]})
fig.suptitle('AGC New (hiss ease) on 6190 kHz USB — the fading wide-audio pirate, 15 min of raw IQ through the real RxPipeline', fontsize=11, x=0.01, ha='left')
a = ax[0]
a.plot(c['t'], c['snrPk'], color=AQUA, lw=0.6, alpha=0.5, label='display SNR (the meter)')
a.plot(c['t'], c['snrS'], color=AQUA, lw=1.6, label='the ease\'s follower (τ 0.8 s)')
a.axhspan(24, 60, color='#eeeeee', zorder=0); a.text(5, 25, 'shelf 0 dB above 24 dB', color=GREY, fontsize=8)
a.axhline(10, color='#bbbbbb', lw=0.8, ls='--'); a.text(5, 1.2, 'full cut (−8 dB) at 10 dB and below (dashed)', color=GREY, fontsize=8)
a.set_ylabel('display SNR, dB'); a.set_ylim(0, 32); a.set_xlim(0, c['t'][-1]); a.legend(loc='upper right', frameon=False, ncol=2)
a.set_title('What drives it — the SNR the listener sees', loc='left', fontsize=9.5)
a = ax[1]
a.plot(c['t'], c['gainDb'], color=ORANGE, lw=1.2, label='treble shelf (2 kHz corner)')
held = c['heldOff'] > 0
a.fill_between(c['t'], -9, 0.5, where=held, color='#dddddd', step='mid', label='stood aside (a steady tone was seen)')
a.set_ylim(-9, 0.5); a.set_xlim(0, c['t'][-1]); a.set_ylabel('shelf, dB'); a.legend(loc='upper left', bbox_to_anchor=(0, -0.08), frameon=False, ncol=2)
_d = np.diff(c['gainDb']); _m = np.abs(_d) > 0.05; _sg = np.sign(_d[_m]); _rev = int(np.sum(_sg[1:] != _sg[:-1])); _min = c['t'][-1] / 60
a.set_title(f'The shelf — mean {c["gainDb"][c["t"] > 10].mean():.1f} dB; it moves {np.abs(_d).sum() / c["t"][-1]:.2f} dB/s on average and turns round '
            f'{_rev / _min:.1f}× a minute (follows the fades, not the meter\'s flicker)', loc='left', fontsize=9.5)
a = ax[2]
t2 = np.arange(len(band_series(old, 2500, 4500))) * 2.0
for x, col, nm in [(old, BLUE, 'AGC Old'), (new, ORANGE, 'AGC New')]:
    a.plot(t2, band_series(x, 2500, 4500), color=col, lw=1.0, label=f'{nm}: hiss band 2.5–4.5 kHz')
    a.plot(t2, band_series(x, 300, 1500), color=col, lw=1.0, ls=':', label=f'{nm}: voice band 0.3–1.5 kHz')
a.set_xlim(0, c['t'][-1]); a.set_ylabel('band power, dB (2 s)'); a.set_xlabel('seconds'); a.legend(loc='lower right', frameon=False, ncol=2, fontsize=8)
a.set_title('Hiss band vs voice band, Old and New — the voice band lines lie on each other', loc='left', fontsize=9.5)
a = ax[3]
f, Po = spec(old); _, Pn = spec(new)
k = (f >= 100) & (f <= 6000)
a.plot(f[k], 10 * np.log10(Po[:, k].mean(0)), color=BLUE, lw=1.2, label='AGC Old')
a.plot(f[k], 10 * np.log10(Pn[:, k].mean(0)), color=ORANGE, lw=1.2, label='AGC New')
gmed = float(np.median(c['gainDb'][c['t'] > 10]))
ref = 10 * np.log10(Po[:, k].mean(0)).max()
a.plot(f[k], ref - 30 + shelf_db(FS, 2000, gmed, f[k]), color=GREY, lw=1, ls='--', label=f'the shelf at its median ({gmed:.1f} dB), offset')
a.set_xlabel('Hz'); a.set_ylabel('mean power, dB'); a.legend(loc='upper right', frameon=False)
a.set_title('The whole 15 min, averaged: the voice region unchanged, the treble eased', loc='left', fontsize=9.5)
for a in ax: a.grid(True, color='#eeeeee', lw=0.6); a.spines[['top', 'right']].set_visible(False)
fig.tight_layout(rect=(0, 0, 1, 0.97)); fig.savefig(PNG, dpi=120); print('plot:', PNG)

# ── per recording ──
def bands(x, lo=10, hi=None):
    x = x[int(lo * FS):int(hi * FS) if hi else None]
    f, P = spec(x, 2400)
    tot = P[:, (f >= 300) & (f < 4500)].sum(1); q = tot <= np.quantile(tot, 0.2)
    b = lambda a, z, rows=slice(None): 10 * np.log10(P[rows][:, (f >= a) & (f < z)].mean() + 1e-30)
    return b(300, 1500), b(2500, 4500), b(2500, 4500, q), b(2000, 3500)
print(f'{"recording":10s} {"snrPk med":>9s} {"shelf mean":>10s} {"min":>6s} {"engaged":>7s} {"changed":>8s} {"voice Δ":>8s} {"hiss Δ":>7s} {"gaps hiss Δ":>11s} {"2–3.5k Δ":>8s}')
for nm in ['r6190', 'v5450', 'v5505', 'q5399', 'am6130', 'am6150', 'sam6130f', 'sam540', 'rtty', 'navtex', 'wefax']:
    try: cc = csvcols(f'{R}/{nm}.csv'); o = load(f'{R}/{nm}_raw.wav'); e = load(f'{R}/{nm}_ease.wav')
    except FileNotFoundError: continue
    m = cc['t'] > 10
    bo, be = bands(o), bands(e)
    changed = np.mean(o != e) * 100
    print(f'{nm:10s} {np.nanmedian(cc["snrPk"][m]):9.1f} {cc["gainDb"][m].mean():10.2f} {cc["gainDb"].min():6.2f} {np.mean(cc["gainDb"][m] < -0.01) * 100:6.0f}% {changed:7.2f}% '
          f'{be[0] - bo[0]:8.2f} {be[1] - bo[1]:7.2f} {be[2] - bo[2]:11.2f} {be[3] - bo[3]:8.2f}')
    if nm == 'navtex':   # on air 0–355 s (display SNR 20–27), then the station stops (noise, SNR ≈ 4)
        dat = cc['t'] < 355
        print(f'{"":10s} while NAVTEX is on air (0–355 s): shelf min {cc["gainDb"][dat].min():.2f} dB; after it, noise only: mean {cc["gainDb"][~dat].mean():.2f} dB')

# ── the clips ──
os.makedirs(SAMP, exist_ok=True)
def clip(nm, out, t0, dur):
    o = load(f'{R}/{nm}_raw.wav')[int(t0 * FS):int((t0 + dur) * FS)]; e = load(f'{R}/{nm}_ease.wav')[int(t0 * FS):int((t0 + dur) * FS)]
    target = 10 ** (-20 / 20)   # both to −20 dBFS RMS: a level difference never decides it
    for x, tag in [(o, 'Old'), (e, 'New')]:
        y = x * (target / (np.sqrt(np.mean(x * x)) + 1e-12)); y = np.clip(y, -1, 1)
        w = wave.open(f'{SAMP}/{out}_AGC-{tag}.wav', 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(FS)
        w.writeframes((y * 32767).astype('<i2').tobytes()); w.close()
    cc = csvcols(f'{R}/{nm}.csv'); m = (cc['t'] >= t0) & (cc['t'] < t0 + dur)
    print(f'clip {out}: {t0:.0f}–{t0 + dur:.0f} s, display SNR median {np.nanmedian(cc["snrPk"][m]):.1f} dB, shelf mean {cc["gainDb"][m].mean():.2f} dB, '
          f'samples differing {np.mean(o != e) * 100:.1f} %')
def weakest(nm, dur, lo=15):
    cc = csvcols(f'{R}/{nm}.csv'); best, bt = 1, lo
    for t0 in np.arange(lo, cc['t'][-1] - dur, 5):
        m = (cc['t'] >= t0) & (cc['t'] < t0 + dur); g = cc['gainDb'][m].mean()
        if g < best: best, bt = g, t0
    return bt
clip('r6190', '6190-pirate-fading', weakest('r6190', 30), 30)
clip('v5450', 'VOLMET-5450', weakest('v5450', 30), 30)
clip('sam540', 'AM-weak-540kHz-SAM', 60, 30)
clip('am6150', 'AM-music-strong-6150kHz', 60, 30)
clip('rtty', 'RTTY-DDH47-147k3', 120, 30)
