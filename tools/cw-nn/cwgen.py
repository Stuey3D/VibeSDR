#!/usr/bin/env python3
"""cwgen.py — ★★ V12 2026-12-01 the CW neural decoder's TRAINING DATA (docs: memory cw_neural_decoder_plan).

Synthetic CW, labelled with its exact text, as the skimmer will see it: the skimmer's OWN short-time spectrum (46.875 Hz bins,
a hop of a quarter window — 5.33 ms — decoders/cw_skimmer.cpp init()), a patch of PATCH bins centred on the signal, log power
relative to the noise floor. So at run time the network needs no FFT of its own — it reads what the skimmer already has.

Impairments, each drawn at random per sample (contest-heavy — the case the classical reader fails):
  · speed 12–50 WPM; a FIST: element jitter, dash/dot ratio, letter and word gaps (keyer-perfect … sloppy hand)
  · keying shape (2–8 ms rise), CHIRP (a few Hz at key-down), DRIFT
  · QSB: a slow fade of up to 20 dB
  · a CO-CHANNEL station (a caller answering on the runner's frequency, 0–120 Hz off, its own speed and level) taking turns
  · QRM: other CW signals 60–400 Hz away
  · white noise: SNR 0 … 30 dB in the signal's bin, most near 10 (the cluster's CW spots: median ≈ 10 dB)
Text: contest runs and replies, ordinary CQs and QSO lines; calls drawn from MASTER.SCP (real call shapes).

  python3 cwgen.py --scp MASTER.SCP --n 20000 --secs 6 --out train.npz
"""
import argparse, random, numpy as np

MORSE = {'A': '.-', 'B': '-...', 'C': '-.-.', 'D': '-..', 'E': '.', 'F': '..-.', 'G': '--.', 'H': '....', 'I': '..', 'J': '.---',
         'K': '-.-', 'L': '.-..', 'M': '--', 'N': '-.', 'O': '---', 'P': '.--.', 'Q': '--.-', 'R': '.-.', 'S': '...', 'T': '-',
         'U': '..-', 'V': '...-', 'W': '.--', 'X': '-..-', 'Y': '-.--', 'Z': '--..', '0': '-----', '1': '.----', '2': '..---',
         '3': '...--', '4': '....-', '5': '.....', '6': '-....', '7': '--...', '8': '---..', '9': '----.', '/': '-..-.', '?': '..--..',
         '=': '-...-', '.': '.-.-.-', ',': '--..--'}
ALPHABET = ' ' + ''.join(sorted(k for k in MORSE))          # CTC classes: 0 = blank, 1 = space, 2… = characters
SYM = {c: i + 1 for i, c in enumerate(ALPHABET)}
FS = 12000.0                 # the generator's rate; the STFT matches the skimmer's bin and hop in Hz and seconds
NFFT = 256                   # 12000 / 256 = 46.875 Hz — the skimmer's binHz
HOP = NFFT // 4              # 5.33 ms — the skimmer's hop
PATCH = 17                   # bins centred on the signal (± 8 × 46.875 ≈ ± 375 Hz)


def texts(calls, rng):
    c = lambda: rng.choice(calls)
    a, b = c(), c()
    n = rng.randint(1, 40)
    rst = rng.choice(['5NN', '599', 'ENN', '579', '5NN'])
    z = rng.choice(['14', '15', '5', '33', '28', '4', '3', '20', '27', '16'])
    # ★ v3 (12-01): a third of samples ordinary QSO traffic — v2 read ragchew text but glued its words (RO3Z K → RO3ZK)
    if rng.random() < 0.35:
        return rng.choice(ragchew(a, b, rst, rng))
    return rng.choice([
        f"CQ TEST {a} {a}", f"TEST {a} {a}", f"{a} TEST", f"CQ {a} TEST", f"TU {a}", f"TU {a} TEST",
        f"{b} {rst} {z}", f"{b} {rst} {n:03d}", f"{a}", f"{a} {a}", f"R {rst} {z} TU",
        f"CQ CQ DE {a} {a} K", f"CQ DE {a} {a} {a} K", f"{b} DE {a} K", f"{b} DE {a} GM OM UR {rst} {rst} BK",
        f"QRZ? DE {a}", f"{b} DE {a} TNX FER CALL", f"= OP {rng.choice(['JOHN', 'HANS', 'MARIO', 'PETE', 'ANNA'])} = QTH {rng.choice(['LONDON', 'BERLIN', 'ROMA', 'PARIS'])} =",
    ])


WORDS = ['GM', 'GE', 'GA', 'TNX', 'FER', 'UR', 'RST', 'RPRT', 'NAME', 'HR', 'IS', 'QTH', 'NR', 'ES', 'WX', 'TEMP', 'RIG',
         'ANT', 'DIPOLE', 'VERT', 'PWR', 'W', 'OM', 'DR', 'HPE', 'CUAGN', 'SOON', '73', '72', 'SK', 'BK', 'R', 'FB', 'QSL',
         'VIA', 'BURO', 'LOTW', 'SUNNY', 'RAIN', 'CLOUDY', 'C', 'ALSO', 'AGN', 'PSE', 'QRS', 'QRM', 'QSB', 'HW', 'CPY', 'SRI']


def runs_text(calls, rng):
    """★ v9 (12-03): a RUNNER's repeated sends, where the next word follows the call at a keyer's gap — v9a's held-out and
    contest errors were all a CQ / TEST glued onto the call (W1AW/4CQ, SP5DU/MCQ, A8VCQ, F5CQT). Portable suffixes included."""
    def call():
        a = rng.choice(calls)
        if '/' not in a and rng.random() < 0.25: a += '/' + rng.choice(['P', 'M', 'QRP', '1', '2', '3', '4', '5', '6', '7', '8', '9'])
        return a
    a, b = call(), call()
    k = rng.choice(['CWT', 'TEST', 'SST', 'MST'])
    return rng.choice([
        f"CQ {k} {a} CQ {k} {a}", f"{a} CQ {k} {a}", f"{a} CQ {k}", f"CQ {a} CQ {a}", f"{a} CQ", f"{a} {a} CQ",
        f"TEST {a} TEST {a}", f"{a} TEST {a} TEST", f"{a} TEST", f"TU {a} CQ", f"TU {a} TEST", f"{b} TU {a} CQ",
        f"CQ {a} {a} CQ", f"{a} CQ CQ {a}", f"{a} DE {b} CQ", f"{a} QRZ", f"{a} QRZ?", f"{a} {k}",
    ])


def ragchew(a, b, rst, rng):
    """Ordinary QSO lines: calls next to the words that glue to them (K, DE, BK, KN) — the v2 failure."""
    filler = ' '.join(rng.choice(WORDS) for _ in range(rng.randint(2, 6)))
    return [f"{b} DE {a} {filler} K", f"{b} DE {a} KN", f"R R {b} DE {a} UR {rst} {rst} {filler} BK", f"{filler} {b} DE {a} K",
            f"CQ CQ CQ DE {a} {a} {a} PSE K", f"{a} {a} {a}", f"TU {filler} 73 {b} DE {a} SK", f"QRL? QRL? CQ DE {a} K"]


def keying(text, wpm, fist, rng):
    """Element on/off runs (seconds) for `text` at `wpm` with a fist: (jitter, dash ratio, letter gap, word gap)."""
    jit, dr, lg, wg = fist
    u = 1.2 / wpm
    runs = []                                    # (on?, seconds)
    for wi, word in enumerate(text.split(' ')):
        if wi: runs.append((False, u * wg * rng.uniform(0.85, 1.2)))
        for ci, ch in enumerate(word):
            if ci: runs.append((False, u * lg * rng.uniform(0.8, 1.25)))
            code = MORSE.get(ch)
            if not code: continue
            for ei, el in enumerate(code):
                if ei: runs.append((False, u * max(0.4, rng.gauss(1.0, jit))))
                runs.append((True, u * (dr if el == '-' else 1.0) * max(0.4, rng.gauss(1.0, jit))))
    return runs


def render(runs, t0, n, rise, rng):
    """A keying envelope (0…1) of n samples from `runs`, starting at t0 s, with raised-cosine edges of `rise` s."""
    env = np.zeros(n, np.float32)
    t = t0
    for on, d in runs:
        a, b = int(t * FS), int((t + d) * FS)
        if on and b > 0 and a < n: env[max(0, a):min(n, b)] = 1.0
        t += d
    k = max(1, int(rise * FS))
    w = np.hanning(2 * k + 1).astype(np.float32); w /= w.sum()
    return np.convolve(env, w, 'same'), t


def stft_patch(x, centre_bin):
    """The skimmer's spectrum: |FFT|² of Hann-windowed NFFT blocks every HOP; PATCH bins around centre_bin (complex input)."""
    win = np.hanning(NFFT).astype(np.float32)
    frames = 1 + (len(x) - NFFT) // HOP
    idx = np.arange(NFFT)[None, :] + HOP * np.arange(frames)[:, None]
    X = np.fft.fftshift(np.fft.fft(x[idx] * win, axis=1), axes=1)
    p = (np.abs(X) ** 2).astype(np.float32)
    c = NFFT // 2 + centre_bin
    return p[:, c - PATCH // 2: c + PATCH // 2 + 1]


def sample(calls, secs, rng, heavy=False, runs=False):
    n = int(secs * FS)
    t = np.arange(n) / FS
    text = runs_text(calls, rng) if runs and rng.random() < 0.7 else texts(calls, rng)
    hand = rng.random() < 0.3                                       # ★ v3: a hand key / bug — slow, irregular, short word gaps
    wpm = rng.uniform(8, 22) if hand else rng.uniform(12, 50)
    fist = ((rng.choice([0.1, 0.15, 0.2]), rng.uniform(2.4, 4.0), rng.uniform(2.2, 4.2), rng.uniform(4.0, 8.0)) if hand else
            (rng.choice([0.0, 0.02, 0.05, 0.1, 0.15]), rng.uniform(2.6, 3.6), rng.uniform(2.6, 3.8), rng.uniform(5.5, 9.0)))
    if runs and not hand:
        # ★ v9 runs set: a keyer with clean letter gaps and word gaps across the whole legal range, half of them tight
        fist = (rng.choice([0.0, 0.02, 0.05]), rng.uniform(2.8, 3.4), rng.uniform(2.5, 3.1), rng.uniform(4.2, 5.5) if rng.random() < 0.5 else rng.uniform(5.5, 8.0))
    elif heavy and not hand and rng.random() < 0.3:
        # ★ v9 (12-03): a TIGHT keyer — contest word gaps cut to 4–5.5 units (the glue busts TUK1LTQ, K8DXQ), letter gaps kept
        # clean (2.4–3.0) so a word gap is still longer than any letter gap and the label's space stays learnable
        fist = (rng.choice([0.0, 0.02, 0.05]), rng.uniform(2.8, 3.4), rng.uniform(2.4, 3.0), rng.uniform(4.0, 5.5))
    runs = keying(text, wpm, fist, rng)
    t0 = rng.uniform(0.05, 0.6)
    env, tend = render(runs, t0, n, rng.uniform(0.002, 0.008), rng)
    if tend > secs - 0.05: return None                               # the text must fit: its label is all of it
    f0 = rng.uniform(-20, 20)                                        # within the centre bin (the detector's offset error)
    drift = rng.uniform(-3, 3) * t                                   # Hz over the sample
    qsb = 10 ** (-rng.uniform(0, 20) * (0.5 + 0.5 * np.sin(2 * np.pi * rng.uniform(0.05, 0.8) * t + rng.uniform(0, 6.3))) / 20)
    # CHIRP: up to 8 Hz higher while keyed (a sagging supply pulls the oscillator) — the frequency follows the envelope
    sig = env * qsb * np.exp(2j * np.pi * np.cumsum(f0 + drift + rng.uniform(0, 8) * env) / FS)
    x = sig.astype(np.complex64)
    # a CO-CHANNEL station taking turns (a caller on the runner's frequency): its own text, speed, level, small offset
    if rng.random() < 0.45:
        tx2 = texts(calls, rng); r2 = keying(tx2, rng.uniform(15, 45), fist, rng)
        e2, _ = render(r2, rng.uniform(0, secs), n, 0.004, rng)
        # ★ v9 heavy: the co-channel station is clearly WEAKER (a label of the main text only is then unambiguous)
        lvl, off2 = (rng.uniform(-30, -8), rng.uniform(-80, 80)) if heavy else (rng.uniform(-25, 3), rng.uniform(-120, 120))
        x += (e2 * 10 ** (lvl / 20) * np.exp(2j * np.pi * off2 * t)).astype(np.complex64)
    for _ in range(rng.randint(1, 4) if heavy else rng.randint(0, 4)):   # QRM: other CW nearby
        e3, _ = render(keying(texts(calls, rng), rng.uniform(15, 40), fist, rng), rng.uniform(-1, secs), n, 0.004, rng)
        if heavy:
            # ★ v9: the 12-03 low-SNR study — misreads cluster at 6–18 dB IN QRM: a STRONG neighbour 50–250 Hz off (half of them
            # inside 120 Hz, leaking into the patch's centre bins), up to 20 dB above the signal
            off = rng.choice([-1, 1]) * (rng.uniform(50, 120) if rng.random() < 0.5 else rng.uniform(120, 250))
            lvl = rng.uniform(-6, 20)
        else:
            off = rng.choice([-1, 1]) * rng.uniform(60, 400); lvl = rng.uniform(-20, 10)
        x += (e3 * 10 ** (lvl / 20) * np.exp(2j * np.pi * off * t)).astype(np.complex64)
    # noise: SNR in the signal's 46.875 Hz bin
    snr = rng.triangular(4, 24, 12) if heavy else rng.triangular(0, 45, 12)   # ★ like real skimmed CW (cluster median ≈ 10 dB per bin), up to 45: contest runners (v2); v9 heavy = the 6–18 dB QRM band
    sigma = np.sqrt(FS / 46.875 / (10 ** (snr / 10)) / 2)
    nr = np.random.default_rng(rng.randint(0, 2**31))
    x += (sigma * (nr.standard_normal(n) + 1j * nr.standard_normal(n))).astype(np.complex64)
    p = stft_patch(x, 0)
    noise = np.median(p) + 1e-12
    feat = np.clip(np.log10(p / noise + 1e-3), -1.0, 5.0).astype(np.float16)   # log power over the noise floor; v2: floor clipped
    label = np.array([SYM[c] for c in text if c in SYM], np.int16)
    return feat, label, text, snr, wpm


def _make(calls, secs, seed, n, heavy=False, runs=False):
    rng = random.Random(seed); feats, labels, meta = [], [], []
    while len(feats) < n:
        s = sample(calls, secs, rng, heavy, runs)
        if s is None: continue
        feats.append(s[0]); labels.append(s[1]); meta.append((s[2], s[3], s[4]))
    return feats, labels, meta


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--scp', required=True); ap.add_argument('--n', type=int, default=20000)
    ap.add_argument('--secs', type=float, default=6.0); ap.add_argument('--out', required=True); ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--workers', type=int, default=0)
    ap.add_argument('--runs', action='store_true', help='v9 (12-03): 70 %% of texts a runner\'s repeated sends (CALL CQ, CQ CWT CALL, CALL TEST…) with keyer gaps — the CQ/TEST glue')
    ap.add_argument('--heavy', action='store_true', help='v9 (12-03): the QRM-heavy set — strong neighbours 50–250 Hz off, a weaker co-channel caller, SNR 4–24 dB, 30 %% tight keyers')
    o = ap.parse_args()
    calls = [l.strip().upper() for l in open(o.scp) if l.strip() and l[0] not in '#!' and all(ch in MORSE for ch in l.strip().upper())]
    # ★ 12-01 every core (one was doing it all): worker k makes its share from seed·1000+k — reproducible for a given --seed/--workers
    import multiprocessing as mp
    workers = max(1, o.workers or (mp.cpu_count() - 2))
    shares = [o.n // workers + (1 if k < o.n % workers else 0) for k in range(workers)]
    with mp.Pool(workers) as pool:
        parts = pool.starmap(_make, [(calls, o.secs, o.seed * 1000 + k, shares[k], o.heavy, o.runs) for k in range(workers)])
    feats, labels, meta = [], [], []
    for f, l, m in parts: feats += f; labels += l; meta += m
    F = np.stack(feats)                                              # [n, frames, PATCH]
    L = np.zeros((len(labels), max(len(l) for l in labels)), np.int16); ln = np.array([len(l) for l in labels], np.int16)
    for i, l in enumerate(labels): L[i, :len(l)] = l
    np.savez_compressed(o.out, feat=F, label=L, label_len=ln, text=np.array([m[0] for m in meta]),
                        snr=np.array([m[1] for m in meta], np.float32), wpm=np.array([m[2] for m in meta], np.float32))
    print('saved', o.out, F.shape, 'classes', len(ALPHABET) + 1)


if __name__ == '__main__':
    main()
