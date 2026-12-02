#!/usr/bin/env python3
"""spotcheck.py — ★ V12 2026-12-02 (v8) how a net reads spot-labelled crops (spotlabel.py): exact / one edit / further, by the
labeller's quality, and per call. Two uses: (1) how many of the labelled calls the net MISSES today (what v8 can teach), and
(2) the HELD-OUT score for model selection (several hundred calls from a separate recording).

  python3 spotcheck.py --model cwnn-v7.pt --sets a.npz,b.npz [--device cuda] [--clean] [--show 20]
--clean keeps only examples with every element right (elem_ok 1) and margin ≥ 1 (the labeller's best).
"""
import argparse, collections, numpy as np, torch
from train import CwNet, greedy
from cwgen import ALPHABET
from reallabel import lev


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--model', required=True, help='one or more, comma-separated'); ap.add_argument('--sets', required=True)
    ap.add_argument('--device', default='cpu'); ap.add_argument('--clean', action='store_true'); ap.add_argument('--show', type=int, default=0)
    o = ap.parse_args()
    X, T, Q = [], [], []
    for f in o.sets.split(','):
        d = np.load(f)
        keep = np.ones(len(d['feat']), bool)
        if o.clean and 'elem_ok' in d: keep = (d['elem_ok'] >= 0.999) & (d['margin'] >= 1)
        X.append(d['feat'][keep]); T += [t.split('|')[0] for t in d['text'][keep]]
        Q += list(zip(d['corr'][keep], d['elem_ok'][keep], d['margin'][keep])) if 'corr' in d else [(1, 1, 1)] * int(keep.sum())
    X = np.concatenate(X)
    for mp in o.model.split(','):
        net = CwNet(classes=len(ALPHABET) + 1); net.load_state_dict(torch.load(mp, map_location='cpu')); net.eval().to(o.device)
        got = []
        with torch.no_grad():
            for i in range(0, len(X), 256):
                lp = net(torch.from_numpy(X[i:i + 256]).to(o.device).float()).cpu()
                got += [greedy(lp[j], ALPHABET) for j in range(lp.shape[0])]
        ex = np.array([g == t for g, t in zip(got, T)]); e1 = np.array([lev(g, t) <= 1 for g, t in zip(got, T)])
        calls = collections.defaultdict(list)
        for g, t in zip(got, T): calls[t].append(g == t)
        callex = np.mean([any(v) for v in calls.values()])
        print(f"{mp}: {len(T)} examples, {len(calls)} calls — read exactly {100 * ex.mean():.1f} %, within one edit {100 * e1.mean():.1f} %; "
              f"calls read exactly at least once {100 * callex:.1f} %")
        q = np.array(Q, dtype=np.float64)
        if len(q) and q.shape[1] == 3:
            for name, m in (('clean (all elements, margin ≥1)', (q[:, 1] >= 0.999) & (q[:, 2] >= 1)), ('the rest', ~((q[:, 1] >= 0.999) & (q[:, 2] >= 1)))):
                if m.sum(): print(f"   {name}: {m.sum()} — exact {100 * ex[m].mean():.1f} %, one edit {100 * e1[m].mean():.1f} %")
        for g, t in list(zip(got, T))[:o.show]: print('   ', t, '←', g)


if __name__ == '__main__':
    main()
