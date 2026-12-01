#!/usr/bin/env python3
"""reallabel.py — ★★ V12 2026-12-01 REAL training examples for the CW net, labelled by M9PSY's spots (Stuart: "improve the reader
… we dont have to worry about external lookups").

Input: a patch dump of a recording of M9PSY's own receiver (kiq-cw-replay with VIBE_CW_PATCHDUMP), and his spots (the comparer's
spots.json, "theirs": call, hz, t). For every signal the current net reads the patches (windowed, as eval_kiq.py); CTC greedy
gives the frame of each character. Where a word the net read is within ONE or TWO edits of a call M9PSY spotted on that frequency
(±200 Hz) within ±10 minutes, that word is cut out — from just after the previous word's last character to just after its own —
and labelled with HIS call. The rest of the 6 s window is filled with this signal's own quiet rows (real noise, no keying).
Exact reads are kept too (they teach the net to hold on to what it already reads).

  python3 reallabel.py --model cwnn-v2-final.pt --patch rec.patch --spots spots.json --out real.npz [--t0 --t1] [--check]
--check decodes every crop with the same net: a crop is clean when the net reads one word from it (no stray neighbour letters).
"""
import argparse, json, collections, numpy as np, torch
from train import CwNet
from cwgen import ALPHABET
from eval_kiq import REC, REC1

W = 1122           # 6 s of 5.33 ms hops (the training window)
HOP = 64 / 12000.0


def lev(a, b):
    p = list(range(len(b) + 1))
    for i, ca in enumerate(a, 1):
        c = [i]
        for j, cb in enumerate(b, 1): c.append(min(p[j] + 1, c[j - 1] + 1, p[j - 1] + (ca != cb)))
        p = c
    return p[-1]


def decode(net, x):
    """[T,17] float → greedy (char, row) list, windowed with quarter overlaps like eval_kiq."""
    xt = torch.tensor(x)[None]
    Q = W // 4
    parts = []
    with torch.no_grad():
        if xt.shape[1] <= W:
            lp = net(xt)[0]
        else:
            for a0 in range(0, xt.shape[1], W - 2 * Q):
                seg = net(xt[:, a0:a0 + W])[0]
                lo = 0 if a0 == 0 else Q // 2
                hi = seg.shape[0] if a0 + W >= xt.shape[1] else seg.shape[0] - Q // 2
                parts.append(seg[lo:hi])
                if a0 + W >= xt.shape[1]: break
            lp = torch.cat(parts, 0)
    best = lp.argmax(-1).tolist(); out = []; prev = 0
    for k, b in enumerate(best):
        if b != prev and b != 0: out.append((ALPHABET[b - 1], min(len(x) - 1, 2 * k)))
        prev = b
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--model', required=True); ap.add_argument('--patch', required=True); ap.add_argument('--spots', required=True)
    ap.add_argument('--out', required=True); ap.add_argument('--t0', type=float, default=0); ap.add_argument('--t1', type=float, default=9e18)
    ap.add_argument('--check', action='store_true'); ap.add_argument('--seed', type=int, default=1)
    o = ap.parse_args()
    rng = np.random.default_rng(o.seed)
    import os
    size = os.path.getsize(o.patch)
    r = np.fromfile(o.patch, dtype=REC if size % 37 == 0 else REC1)
    if 'sc' in r.dtype.names: r['id'] = (r['sc'].astype(np.int64) * 1000003 + r['id']) % 2147483647
    net = CwNet(classes=len(ALPHABET) + 1); net.load_state_dict(torch.load(o.model, map_location='cpu')); net.eval()
    d = json.load(open(o.spots))
    S = [x for x in d['theirs'].values() if o.t0 - 600 <= x['t'] <= o.t1 + 600 and all(ch in ALPHABET for ch in x['call'])]
    by = collections.defaultdict(list)
    for i in np.argsort(r['t'], kind='stable'): by[int(r['id'][i])].append(i)
    feats, labels, texts, kinds = [], [], [], collections.Counter()
    for sid, idx in by.items():
        if len(idx) < 120: continue
        rows = r[idx]
        x = np.clip(rows['v'].astype(np.float32) / 40.0, -1.0, 5.0)
        rf = float(np.median(rows['rf']))
        cand = [s for s in S if abs(s['hz'] - rf) <= 200]
        if not cand: continue
        quiet = np.where(x.max(1) < 0.6)[0]                      # this signal's own rows with no keying in any bin
        if len(quiet) < 200: continue
        chars = decode(net, x)
        # words with the row of each character's emission
        words = []; cur = [];
        for c, k in chars + [(' ', len(x) - 1)]:
            if c == ' ':
                if cur: words.append(cur); cur = []
            else: cur.append((c, k))
        for wi, wd in enumerate(words):
            txt = ''.join(c for c, _ in wd)
            t = int(rows['t'][wd[-1][1]]) / 1000.0
            best = None
            for s in cand:
                if abs(s['t'] - t) > 600: continue
                e = lev(txt, s['call'])
                c = s['call']
                # ★ only where the crop holds the WHOLE call: same length (wrong letters), or one letter more / fewer in the
                #   middle with the same first and last characters. A read cut at either end ("8KUD", "1IHF" — the rest went to the
                #   neighbouring word) or with a letter stuck on ("R7TW0" — its marks are in the crop) would teach invention.
                whole = len(txt) == len(c) or (abs(len(txt) - len(c)) == 1 and txt[0] == c[0] and txt[-1] == c[-1])
                if whole and e <= min(2, len(c) // 3) and (best is None or e < best[0]): best = (e, c)
            if not best: continue
            a = (words[wi - 1][-1][1] + 10) if wi > 0 else max(0, wd[0][1] - 400)   # just after the previous word's last emission
            # ★★ 12-01 v4 lesson: the crop must carry the WORD GAPS and the label its spaces (" CALL "), or the net forgets the
            #    space and glues the call to the next word on a live band (NA8V5CQ, WR2G5CQ). The crop now runs to just before
            #    the NEXT word's first emission (the gap after), capped at 0.8 s past this word's end.
            nxt = words[wi + 1][0][1] - 10 if wi + 1 < len(words) else len(x)
            b = min(len(x), max(wd[-1][1] + 20, min(nxt, wd[-1][1] + 150)))
            if b - a < 40 or b - a > W - 60: continue
            crop = x[a:b]
            win = x[quiet[rng.integers(0, len(quiet), W)]].copy()   # real quiet rows, shuffled
            at = int(rng.integers(20, W - len(crop) - 20))
            win[at:at + len(crop)] = crop
            feats.append(win.astype(np.float16)); labels.append([ALPHABET.index(ch) + 1 for ch in ' ' + best[1] + ' ']); texts.append(f"{best[1]}|{txt}")
            kinds['exact' if best[0] == 0 else f'fixed{best[0]}'] += 1
    if not feats: print('no examples'); return
    L = np.zeros((len(labels), max(len(l) for l in labels)), np.int16); ln = np.array([len(l) for l in labels], np.int16)
    for i, l in enumerate(labels): L[i, :len(l)] = l
    np.savez_compressed(o.out, feat=np.stack(feats), label=L, label_len=ln, text=np.array(texts))
    print(f"{len(feats)} examples → {o.out}: {dict(kinds)}")
    if o.check:
        clean = right = 0
        for f, t in zip(feats, texts):
            got = ''.join(c for c, _ in decode(net, f.astype(np.float32))).strip()
            clean += ' ' not in got; right += got == t.split('|')[0]
        print(f"check: one word read from the crop {clean}/{len(feats)}; the net already reads it right {right}/{len(feats)}")
        for t in texts[:25]: print('  ', t)


if __name__ == '__main__':
    main()
