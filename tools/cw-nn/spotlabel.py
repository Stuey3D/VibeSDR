#!/usr/bin/env python3
"""spotlabel.py — ★★ V12 2026-12-02 (v8) REAL training examples labelled from M9PSY's SPOTS DIRECTLY, whatever our net reads.

v4–v7 (reallabel.py) kept only the words our net already read within two edits of M9PSY's call, so ~90 % of the examples were
calls the net could read — it never learnt the ones it misses (memory: cw_neural_decoder_plan, "v7 RESULT"). Here the net plays
no part in choosing or aligning an example:

  for every M9PSY spot (call, Hz, t) inside the recording
    · every signal in the skimmer's patch dump within ±FREQ Hz of his frequency, from t−BEFORE to t+AFTER seconds
    · the KEYING ENVELOPE (bins 7–9 of the 17, the signal's own ±47 Hz) is matched against the call's own Morse TEMPLATE
      (dits, dahs, gaps, at every speed 14–55 WPM), by normalised correlation — the template carries silence each side, so a
      match wants a whole word, not the middle of a longer one
    · QUALITY per example: the correlation; the MARGIN over the best one-character variant of the call at the same place and
      speed (the keying is this call and not a neighbour's); the word gaps either side (a call glued into a longer word is
      rejected). No keyed match → no example.
    · every separate copy of the call in the span is an example (a runner sends his call every few seconds), up to --copies
  the crop runs from the previous keying (≤ 0.8 s) to the next (≤ 0.8 s); the rest of the 6 s window is this signal's own
  quiet rows (as reallabel.py, so the two sets mix) — labelled " CALL ".

  python3 spotlabel.py --patch rec.patch --spots spots.json --out spot_rec.npz [--band-hz 7030000] [--min-corr 0.6]
The npz also carries per example: corr, margin, wpm, gap0/gap1 (units), the spot's t/Hz and the signal's RF, so a set can be
re-filtered at training time without labelling again. Reads the patch through a memmap (never whole) — a 3 h dump is ~600 MB.
"""
import argparse, json, os, collections, numpy as np
from cwgen import ALPHABET, MORSE

W = 1122                       # 6 s of 5.33 ms hops (the training window)
HOP_S = 64 / 12000.0
REC1 = np.dtype([('t', '<i8'), ('id', '<i4'), ('rf', '<f4'), ('v', 'i1', 17)])
REC = np.dtype([('t', '<i8'), ('sc', '<i4'), ('id', '<i4'), ('rf', '<f4'), ('v', 'i1', 17)])
CHARS = [c for c in MORSE if c.isalnum() or c == '/']


def elements(text):
    """[(on, units)] for a word: dit 1, dah 3, element gap 1, letter gap 3."""
    out = []
    for i, ch in enumerate(text):
        if i: out.append((0, 3))
        for j, e in enumerate(MORSE[ch]):
            if j: out.append((0, 1))
            out.append((1, 1 if e == '.' else 3))
    return out


def template(text, u, pad):
    """0/1 keying at the hop rate for unit u hops (fractional — area-sampled at 8× and averaged), with pad units of silence
    either side. Returns (template, start of keying, end of keying) in hops."""
    el = elements(text)
    units = sum(n for _, n in el)
    sub = 8
    L = int(np.ceil((units + 2 * pad) * u))
    hi = np.zeros(L * sub, np.float32)
    x = pad * u * sub
    for on, n in el:
        a, b = int(round(x)), int(round(x + n * u * sub))
        if on: hi[a:b] = 1
        x += n * u * sub
    return hi.reshape(L, sub).mean(1), int(round(pad * u)), int(round((pad + units) * u))


def slide_corr(x, m):
    """Pearson correlation of template m with every window of x (valid positions only)."""
    L = len(m); N = len(x)
    if N < L: return np.zeros(0)
    n = 1 << int(np.ceil(np.log2(N + L)))
    xm = np.fft.irfft(np.fft.rfft(x, n) * np.conj(np.fft.rfft(m, n)), n)[:N - L + 1]
    cs = np.concatenate([[0], np.cumsum(x)]); cs2 = np.concatenate([[0], np.cumsum(x * x)])
    sx = cs[L:] - cs[:-L]; sxx = cs2[L:] - cs2[:-L]
    mm = m.mean(); sm = np.sqrt(((m - mm) ** 2).sum())
    vx = np.sqrt(np.maximum(sxx - sx * sx / L, 1e-9))
    return (xm - sx * mm) / (vx * sm + 1e-9)


def _code_edits(a, b):
    """Edit distance between two Morse codes (element strings)."""
    p = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        c = [i]
        for j, cb in enumerate(b, 1): c.append(min(p[j] + 1, c[j - 1] + 1, p[j - 1] + (ca != cb)))
        p = c
    return p[-1]


# ★ the decoys for each character: those whose code is ONE element away (a dit lost or added, a dit read as a dah) — what a
#   fade, QRM or a misjudged gap turns a character into
NEIGH = {c: [d for d in CHARS if d != c and _code_edits(MORSE[c], MORSE[d]) == 1] for c in MORSE}


class Keying:
    """The keyed/unkeyed decision of an envelope, with O(1) "fraction keyed" over any span."""
    def __init__(self, e):
        self.n = len(e); self.c = np.concatenate([[0], np.cumsum(e > 0.5)])
    def frac(self, a, b):
        a, b = max(0, int(round(a))), min(self.n, int(round(b)))
        return (self.c[b] - self.c[a]) / (b - a) if b > a else -1.0

    def char_errors(self, ch, s, u):
        """Elements of one character laid from hop s at unit u that disagree with the keying (interior ≥ 80 % keyed for a
        mark, ≤ 20 % for an element gap). → (errors, elements, end hop)."""
        x = s; bad = 0; n = 0
        for j, el in enumerate(MORSE[ch]):
            if j:
                f = self.frac(x + 0.25 * u, x + 0.75 * u); bad += not (0 <= f <= 0.2); n += 1; x += u
            d = u if el == '.' else 3 * u
            f = self.frac(x + 0.25 * u, x + d - 0.25 * u); bad += f < 0.8; n += 1; x += d
        return bad, n, x

    def silent(self, a, b, u):
        """A gap that must be unkeyed (its interior, a quarter unit in): 0 if it is, 1 if not."""
        a, b = a + 0.25 * u, b - 0.25 * u
        f = self.frac(a, b)
        if f > 0.2: return 1
        # ★ and no element-sized keying anywhere in it: a dit in a long gap is under 20 % of it (R read as N passed)
        x = a
        while x + 0.75 * u <= b:
            if self.frac(x, x + 0.75 * u) > 0.6: return 1
            x += 0.25 * u
        return 0

    def align(self, text, u, p, pad=3):
        """The call laid out character by character: each character may start up to 0.6 units early or 1.5 late against
        the last one's end + a letter gap (keyers' letter spacing and hand timing drift), the best fit chosen greedily.
        → (errors, elements, [(start, end) per character])."""
        spans = []; bad = 0; n = 0; end = p + pad * u
        for i, ch in enumerate(text):
            nom = end if i == 0 else end + 3 * u
            lo, hi = (-u, u) if i == 0 else (-0.6 * u, 1.5 * u)
            best = None
            for off in np.arange(int(np.floor(lo)), int(np.ceil(hi)) + 1):
                s0 = nom + off
                b0, n0, e0 = self.char_errors(ch, s0, u)
                g = self.silent(s0 - pad * u, s0, u) if i == 0 else self.silent(end, s0, u)
                key = (b0 + g, abs(off))
                if best is None or key < best[0]: best = (key, b0 + g, n0 + 1, s0, e0)
            bad += best[1]; n += best[2]; spans.append((best[3], best[4])); end = best[4]
        bad += self.silent(end, end + pad * u, u); n += 1
        return bad, n, spans

    def margin(self, text, u, spans, pad=3):
        """For each character, the errors of its best one-element neighbour (from the same start ±0.5 unit, the space up to
        the next character's start — or the word gap — to be unkeyed) minus its own. The MINIMUM over characters: ≥ 1 means
        every character of the call explains the keying better than any character a lost/added element would make it."""
        worst = 99
        for i, ch in enumerate(text):
            s0, e0 = spans[i]
            nxt = spans[i + 1][0] if i + 1 < len(text) else e0 + pad * u
            own = self.char_errors(ch, s0, u)[0] + self.silent(e0, nxt, u)
            alt = 99
            for d in NEIGH[ch]:
                for off in (-0.5 * u, 0, 0.5 * u):
                    b, _, e1 = self.char_errors(d, s0 + off, u)
                    gap = self.silent(e1, nxt, u) if e1 < nxt - 0.5 * u else (2 if e1 > nxt + 0.25 * u else 0)
                    alt = min(alt, b + gap)
            worst = min(worst, alt - own)
        return worst


# ★★ v8 CONTEXT WINDOWS (--context): the isolated crops above teach reading a call in silence, but on the contest 40 of the 86
#    calls v7 reads at 96 % from a clean crop were never spotted — 16 never read whole in the running text (the words around
#    them), 24 read but in a caller's context. A context window keeps the REAL words either side, and is kept only when EVERY
#    word in it is explained by a token — the contest words, the exchanges, or a call M9PSY spotted near that time — each laid
#    out element by element with at most one wrong element and margin ≥ 1 over its one-element decoys. Label = the words.
CONTEST_WORDS = ['CQ', 'TEST', 'TU', 'DE', 'K', 'R', 'QRZ', '?', 'AGN', 'NR', 'EE', 'TNX', '73', 'GL', 'UR', 'RR', 'QSL',
                 '5NN', '599', 'ENN', '5NNN', 'NN', 'QRL', 'CFM', 'SRI', 'CL', 'BK', 'FB', 'GM', 'GA', 'GE', 'OK', 'UP', 'QRS', 'PSE', 'W']


def exchange_tokens():
    """CQ WW zones 1–40 as sent: digits, a leading zero, cut numbers (T = 0, N = 9, A = 1, E = 5), and run onto the report."""
    out = set()
    cut = {'0': 'T', '9': 'N', '1': 'A', '5': 'E'}
    for z in range(1, 41):
        for s in {str(z), f'{z:02d}'}:
            forms = {s}
            for i, ch in enumerate(s):
                for f in list(forms):
                    if f[i] in cut: forms.add(f[:i] + cut[f[i]] + f[i + 1:])
            for f in forms: out.add(f); out.add('5NN' + f); out.add('599' + f)
    return out


def token_units(tk):
    return sum(n for _, n in elements(tk))


def explain(K, tokens, ws, we, u):
    """The token that lays out over the keyed word [ws, we] with the fewest wrong elements (≤ 1), a margin ≥ 1 over its
    one-element decoys, and no other token as good. → (token, errors, margin) or None."""
    D = we - ws
    best = []
    for tk, un in tokens:
        uu = D / max(1e-6, un - 0.3)                                       # marks smear by ~a third of a unit at the edges
        if not (0.6 * u <= uu <= 1.6 * u): continue
        r = min((K.align(tk, uu * f, ws - 3 * uu * f) + (uu * f,) for f in (0.94, 0.97, 1.0, 1.03, 1.06)), key=lambda z: z[0])
        best.append((r[0], tk, r[2], r[3]))
    if not best: return None
    best.sort(key=lambda z: z[0])
    bad, tk, spans, uu = best[0]
    if bad > 1: return None
    if len(best) > 1 and best[1][0] <= bad: return None                     # two tokens fit as well: ambiguous
    mg = K.margin(tk, uu, spans)
    return (tk, bad, mg) if mg >= 1 else None


def context_window(e, x, a, b, u, call, tokens, rng):
    """Grow a window from the call outwards, word by word, while every word is explained (≤ W rows). → (rows, text) or None."""
    mark = e > 0.5
    idx = np.where(mark)[0]
    if not len(idx): return None
    cuts = np.where(np.diff(idx) > 4.5 * u)[0]
    words = [(int(idx[s]), int(idx[t])) for s, t in zip(np.r_[0, cuts + 1], np.r_[cuts, len(idx) - 1])]
    ci = [i for i, (s0, s1) in enumerate(words) if s1 >= a and s0 <= b]
    if len(ci) != 1: return None
    ci = ci[0]
    K = Keying(e)
    lo, hi, text = ci, ci, [call]
    grew = True
    while grew:
        grew = False
        for side in (-1, 1):
            j = lo - 1 if side < 0 else hi + 1
            if j < 0 or j >= len(words): continue
            s0 = words[j][0] if side < 0 else words[lo][0]; s1 = words[hi][1] if side < 0 else words[j][1]
            if s1 - s0 + 2 * u * 3 > W - 60: continue
            got = explain(K, tokens, words[j][0], words[j][1], u)
            if not got: continue
            if side < 0: lo = j; text.insert(0, got[0])
            else: hi = j; text.append(got[0])
            grew = True
    if hi == lo: return None
    g0 = (words[lo][0] - (words[lo - 1][1] if lo > 0 else -10 ** 6)) / u
    g1 = ((words[hi + 1][0] if hi + 1 < len(words) else 10 ** 6) - words[hi][1]) / u
    pa = max(0, words[lo][0] - int(min(150, (g0 - 2.5) * u))); pb = min(len(x), words[hi][1] + int(min(150, (g1 - 2.5) * u)))
    if pb - pa > W - 60: return None
    return pa, pb, ' '.join(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--patch', required=True); ap.add_argument('--spots', required=True); ap.add_argument('--out', required=True)
    ap.add_argument('--band-hz', type=float, default=0, help='the recording\'s centre (default: from the file name m9_<Hz>_…)')
    ap.add_argument('--span', type=float, default=48000)
    ap.add_argument('--freq', type=float, default=150, help='± Hz from his spot to a signal of ours')
    ap.add_argument('--before', type=float, default=60); ap.add_argument('--after', type=float, default=8)
    ap.add_argument('--min-corr', type=float, default=0.55); ap.add_argument('--copies', type=int, default=4)
    ap.add_argument('--seed', type=int, default=1)
    ap.add_argument('--context', default='', help='also write CONTEXT windows (the real words around the call, every one explained) to this npz')
    o = ap.parse_args()
    rng = np.random.default_rng(o.seed)
    size = os.path.getsize(o.patch)
    r = np.memmap(o.patch, dtype=REC if size % 37 == 0 else REC1, mode='r')
    tms = r['t']                                                          # time-ordered (the dump is written hop by hop)
    t0, t1 = tms[0] / 1e3, tms[-1] / 1e3
    hz0 = o.band_hz or float(os.path.basename(o.patch).split('_')[1])
    d = json.load(open(o.spots))['theirs'].values()
    S = sorted({(x['call'].upper(), round(x['hz'] / 100) * 100, int(x['t'])) for x in d
                if t0 + 5 <= x['t'] <= t1 + 5 and abs(x['hz'] - hz0) <= o.span and len(x['call']) >= 3
                and all(ch in MORSE for ch in x['call'].upper())}, key=lambda s: s[2])
    print(f"{len(S)} M9PSY spots in the recording ({(t1 - t0) / 60:.0f} min, {len(set(s[0] for s in S))} calls)", flush=True)
    U = 225.0 / np.geomspace(14, 55, 64)                                  # unit length in hops, 14–55 WPM
    feats, labels, texts, meta = [], [], [], []
    seen = set(); why = collections.Counter()
    cfeat, clab, ctext = [], [], []
    EXCH = exchange_tokens()
    allsp = sorted(((s[2], s[0]) for s in S))
    for call, hz, ts in S:
        i0, i1 = np.searchsorted(tms, [(ts - o.before) * 1000, (ts + o.after) * 1000])
        if i1 - i0 < 200: why['no data'] += 1; continue
        sub = r[i0:i1]
        near = np.abs(sub['rf'] - hz) <= o.freq
        ids = collections.Counter(sub['id'][near].tolist())
        found = []
        for sid, n in ids.most_common(4):
            if n < 300: continue
            rows = sub[sub['id'] == sid]
            if abs(float(np.median(rows['rf'])) - hz) > o.freq: continue
            x = np.clip(rows['v'].astype(np.float32) / 40.0, -1.0, 5.0)       # what the net sees (eval_kiq's normalisation)
            env = x[:, 7:10].max(1)
            lo, hi = np.percentile(env, 30), np.percentile(env, 97)
            if hi - lo < 0.5: continue                                         # under ~5 dB of keying: nothing to match
            # ★ normalised to the LOCAL keying level (the running peak over ±0.6 s), so a fade does not drop marks under 0.5
            pk = np.lib.stride_tricks.sliding_window_view(np.pad(env, 112, mode='edge'), 225).max(1)
            pk = np.maximum(pk, lo + 0.6 * (hi - lo))                       # a fade of up to ~40 % of the keying range in dB
            e = np.clip((env - lo) / (pk - lo), 0, 1)
            mark = e > 0.5
            prof = np.full(len(e), -1.0); profu = np.zeros(len(e))
            for u in U:
                m, ka, kb = template(call, u, 3)
                c = slide_corr(e, m)
                if not len(c): continue
                better = c > prof[:len(c)]
                prof[:len(c)][better] = c[better]; profu[:len(c)][better] = u
            # peaks: the best positions, separate copies (no overlap)
            order = np.argsort(-prof)
            taken = []
            for p in order[:400]:
                if prof[p] < o.min_corr or len(taken) >= o.copies: break
                u = profu[p]
                # the call laid out character by character at speeds ±4 % around the match: the fewest wrong elements
                K = Keying(e)
                bad, nel, spans, u = min((K.align(call, uu, p) + (uu,) for uu in u * np.linspace(0.96, 1.04, 9)),
                                         key=lambda z: (z[0], abs(z[3] - u)))
                a, b = int(spans[0][0]), int(np.ceil(spans[-1][1]))
                if any(not (b < ta or a > tb) for ta, tb, *_ in taken): continue
                mg = K.margin(call, u, spans)
                # word gaps either side, in units: the call is a whole word, not part of a longer one
                #   (keying edges, looked for from half a unit outside the aligned call — the alignment may start a hop or two
                #   inside the smeared edge of the first mark); a letter gap is 3 units, a word gap 7
                h = int(round(0.5 * u))
                mk0 = np.where(mark[:max(0, a - h)])[0]; mk1 = np.where(mark[min(len(e), b + h):])[0]
                g0 = (a - (mk0[-1] if len(mk0) else -10 ** 6)) / u; g1 = ((mk1[0] + b + h if len(mk1) else 10 ** 6) - b) / u
                taken.append((a, b, float(prof[p]), mg, 1 - bad / nel, g0, g1, u, sid, rows, x, e))
            found += taken
        if not found: why['no keyed match'] += 1; continue
        for a, b, cc, mg, eok, g0, g1, u, sid, rows, x, e in found:
            key = (int(sid), int(rows['t'][a]) // 500)
            if key in seen: why['dup'] += 1; continue
            seen.add(key)
            if g0 < 4.5 or g1 < 4.5: why['glued'] += 1; continue
            if o.context and eok >= 0.9:
                near_calls = {c for t_, c in allsp if abs(t_ - ts) <= 1200}
                toks = [(tk, token_units(tk)) for tk in set(CONTEST_WORDS) | EXCH | near_calls if len(elements(tk)) >= 2]   # never a lone dit/dah (E, T: noise or a cut-off tail)
                got = context_window(e, x, a, b, u, call, toks, rng)
                if got:
                    ca, cb, ctx_text = got
                    quiet = np.where(x.max(1) < 0.6)[0]
                    if len(quiet) >= 200:
                        win = x[quiet[rng.integers(0, len(quiet), W)]].copy()
                        at = int(rng.integers(20, W - (cb - ca) - 20))
                        win[at:at + cb - ca] = x[ca:cb]
                        cfeat.append(win.astype(np.float16)); clab.append([ALPHABET.index(ch) + 1 for ch in ' ' + ctx_text + ' '])
                        ctext.append(f"{ctx_text}|{call}"); why['context'] += 1
            # the crop: back to just after the previous keying, on to just before the next (each ≤ 0.8 s)
            #   (2.5 units short of the neighbours' marks — their smeared tails read as a stray T/E: "TK1OV", "TOM3EVR")
            pa = a - min(150, int((g0 - 2.5) * u)); pb = b + min(150, int((g1 - 2.5) * u))
            pa, pb = max(0, pa), min(len(x), pb)
            if pb - pa > W - 60: why['too long'] += 1; continue
            quiet = np.where(x.max(1) < 0.6)[0]
            if len(quiet) < 200: why['no quiet rows'] += 1; continue
            win = x[quiet[rng.integers(0, len(quiet), W)]].copy()
            at = int(rng.integers(20, W - (pb - pa) - 20))
            win[at:at + pb - pa] = x[pa:pb]
            feats.append(win.astype(np.float16))
            labels.append([ALPHABET.index(ch) + 1 for ch in ' ' + call + ' '])
            texts.append(f"{call}|c{cc:.2f} e{eok:.2f} m{mg:+d}")
            meta.append((cc, mg, eok, 225.0 / u, min(g0, 99), min(g1, 99), ts, hz, float(np.median(rows['rf'])), int(sid)))
            why['kept'] += 1
    if not feats: print('no examples', dict(why)); return
    L = np.zeros((len(labels), max(len(l) for l in labels)), np.int16); ln = np.array([len(l) for l in labels], np.int16)
    for i, l in enumerate(labels): L[i, :len(l)] = l
    M = np.array(meta, np.float64)
    np.savez_compressed(o.out, feat=np.stack(feats), label=L, label_len=ln, text=np.array(texts),
                        corr=M[:, 0].astype(np.float32), margin=M[:, 1].astype(np.float32), elem_ok=M[:, 2].astype(np.float32),
                        wpm=M[:, 3].astype(np.float32), gap0=M[:, 4].astype(np.float32), gap1=M[:, 5].astype(np.float32),
                        spot_t=M[:, 6], spot_hz=M[:, 7], rf=M[:, 8].astype(np.float32), sid=M[:, 9].astype(np.int64))
    if o.context and cfeat:
        L = np.zeros((len(clab), max(len(l) for l in clab)), np.int16); ln = np.array([len(l) for l in clab], np.int16)
        for i, l in enumerate(clab): L[i, :len(l)] = l
        np.savez_compressed(o.context, feat=np.stack(cfeat), label=L, label_len=ln, text=np.array(ctext))
        print(f"{len(cfeat)} context windows → {o.context}; e.g. " + ' · '.join(t.split('|')[0] for t in ctext[:12]))
    calls = set(t.split('|')[0] for t in texts)
    print(f"{len(feats)} examples, {len(calls)} calls → {o.out}: {dict(why)}")
    print(f"corr median {np.median(M[:, 0]):.2f}, elements right median {np.median(M[:, 2]):.2f}, margin ≥1 {np.mean(M[:, 1] >= 1):.0%}, "
          f"wpm median {np.median(M[:, 3]):.0f}")


if __name__ == '__main__':
    main()
