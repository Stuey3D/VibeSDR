#!/usr/bin/env python3
"""eval_kiq.py — ★★ V12 2026-12-01 score a trained CW net on REAL IQ, offline, the way the skimmer would use it.

Input: a patch dump from the skimmer (kiq-cw-replay with VIBE_CW_PATCHDUMP=<file>: every confirmed signal, every hop, its
17-bin patch as int8 = 40·log10(P / (noise·ln 2))). For each signal the net reads its patches in time order (causal — as it
would run live), CTC greedy-decodes the text, then calls are found with the skimmer's rules, simplified:
  · a call is IDENTIFIED after CQ / DE / TEST / TU, or as "CALL TEST", or sent twice ("G4ABC G4ABC")
  · a SPOT needs 2 copies at that frequency (±150 Hz), 3 in TEST context unless the call is on MASTER.SCP
Output: spots in kiq-cw-replay's CSV (utc,call,khz,snr,how,wpm) — scored by the same tools as the classical skimmer.

  python3 eval_kiq.py --model cwnn.pt --patch seg.patch --scp MASTER.SCP --out kiq-nn.csv [--text texts.txt]
"""
import argparse, re, time, collections, numpy as np, torch
from train import CwNet, greedy
from cwgen import ALPHABET

REC1 = np.dtype([('t', '<i8'), ('id', '<i4'), ('rf', '<f4'), ('v', 'i1', 17)])                        # 33 B (before 12-01 03:00)
REC = np.dtype([('t', '<i8'), ('sc', '<i4'), ('id', '<i4'), ('rf', '<f4'), ('v', 'i1', 17)])          # 37 B: + the skimmer's scope
CALL = re.compile(r'^(?=.*\d)(?=.*[A-Z])[A-Z0-9]{1,3}\d[A-Z0-9]{0,3}[A-Z](/[A-Z0-9]{1,4})?$')


def is_call(w):
    w2 = w.split('/')[0] if '/' in w and len(w.split('/')[0]) >= 3 else w
    if (w2.startswith('TES') or w2.startswith('CQ')) and w2 not in SCP: return False   # ★ a contest word's front glued on (TES9R); real TES…/CQ… calls exist
    h = len(w2) // 2
    if len(w2) % 2 == 0 and w2[:h] == w2[h:]: return False                 # ★ one string read twice, glued (38W38W)
    return 3 <= len(w2) <= 10 and bool(CALL.match(w2))


def unglue(w):
    """★ 12-01 a contest word glued to a call (the net misses the gap before CQ: "NR4MCQ", "K2SSSTEST") → the two words."""
    # trailing glue first, then leading, repeated ("TESTWJ1UCQ" → TEST WJ1U CQ — "WJ1UCQ" is itself call-shaped)
    for g in ('TEST', 'CQ', 'TU'):
        if len(w) > len(g) + 2 and w.endswith(g) and (is_call(w[:-len(g)]) or any(w[:-len(g)].startswith(h) for h in ('TEST', 'CQ', 'TU'))):
            return unglue(w[:-len(g)]) + [g]
    for g in ('TEST', 'CQ', 'TU'):
        if len(w) > len(g) + 2 and w.startswith(g) and is_call(w[len(g):]): return [g] + unglue(w[len(g):])
    # ★ v8 (--unglue2, off by default): the report or a DE glued onto a KNOWN call (N1URNN, K3LRNN, WR2G5NN, DESE5T) — the
    #   v8 net reads runs of words and glues these where v7 read only one word
    if UNGLUE2:
        for g in ('5NN', 'ENN', '599', 'NN'):
            if w.endswith(g) and w[:-len(g)] in SCP: return [w[:-len(g)], g]
        if w.startswith('DE') and w[2:] in SCP: return ['DE', w[2:]]
    # ★ a TEST with a letter lost, glued on (WK2GEST, K1BXST, TES9R…) — split ONLY when the rest is a known call (MASTER.SCP)
    for frag in ('EST', 'TST', 'TES', 'ST'):
        if w.endswith(frag) and w[:-len(frag)] in SCP: return [w[:-len(frag)], 'TEST']
        if w.startswith(frag) and w[len(frag):] in SCP: return ['TEST', w[len(frag):]]
    return [w]


SCP = set()
UNGLUE2 = False
RPT = True
import os; RPT_NEED = int(os.environ.get("RPT_NEED", "2"))   # copies a caller needs (1 → 1.9 % busts on CQ WW)
RPT_ANY = False   # callers off MASTER.SCP too (78 % on CQ WW — too loose)


def identify(words):
    """The skimmer's identify(), simplified: (call, how) from the last words, or None."""
    n = len(words)
    if n < 2: return None
    c, p = words[-1], words[-2]
    if c == 'TEST' and is_call(p): return p, 'TEST'
    # ★ 12-01 a CALLER, echoed by the runner with the report: "DK8QY 5NN" — the runner has copied it (M9PSY spots callers;
    #   we never did). A spot from one copy only when the call is on MASTER.SCP, two otherwise (see the spot rule)
    if RPT and c in ('5NN', '599', 'ENN', '5N', '59') and is_call(p) and (p in SCP or RPT_ANY): return p, 'RPT'
    if not is_call(c): return None
    if p in ('DE', 'TU'): return c, 'TEST' if 'TEST' in words[-6:] else 'DE'
    if p in ('CQ', 'TEST'): return c, 'TEST' if (p == 'TEST' or 'TEST' in words[-6:]) else 'CQ'
    if p == c: return c, 'TEST' if 'TEST' in words[-6:] else 'DE'
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--model', required=True); ap.add_argument('--patch', required=True); ap.add_argument('--scp', required=True)
    ap.add_argument('--out', required=True); ap.add_argument('--text', default='')
    ap.add_argument('--no-rpt', action='store_true', help='do not spot callers from the runner\'s "CALL 5NN"')
    ap.add_argument('--v2', action='store_true', help='the 37-byte records (with the skimmer scope) when the size fits both')
    ap.add_argument('--unglue2', action='store_true', help='v8: also split a report (5NN/ENN/599/NN) or a DE glued onto a MASTER.SCP call')
    ap.add_argument('--device', default='cpu', help='cpu, or cuda: the net on the GPU (the full contest in a few minutes, not ~12 at 4 cores)')
    o = ap.parse_args()
    scp = set(l.strip().upper() for l in open(o.scp) if l.strip() and l[0] not in '#!')
    SCP.update(scp)
    global RPT, UNGLUE2; RPT = not o.no_rpt; UNGLUE2 = o.unglue2
    import os
    size = os.path.getsize(o.patch)
    r = np.fromfile(o.patch, dtype=REC if size % 37 == 0 and size % 33 != 0 else REC1 if size % 33 == 0 and size % 37 != 0 else (REC if o.v2 else REC1))
    if 'sc' in r.dtype.names: r['id'] = (r['sc'].astype(np.int64) * 1000003 + r['id']) % 2147483647   # one key per skimmer + signal
    import os; v1 = 'v1' in os.path.basename(o.model)
    net = CwNet(classes=len(ALPHABET) + 1, **({'c1': 48, 'c2': 64, 'hid': 96, 'bn': False} if v1 else {})); net.load_state_dict(torch.load(o.model, map_location='cpu')); net.eval(); net.to(o.device)
    by = collections.defaultdict(list)
    for i in np.argsort(r['t'], kind='stable'): by[int(r['id'][i])].append(i)
    copies = collections.defaultdict(list)          # (call, ~kHz) → [(t, how, rf)]
    spots = []; texts = []
    hop_ms = 1000.0 * 64 / 12000                    # 5.33 ms (the skimmer's hop)
    for sid, idx in by.items():
        if len(idx) < 60: continue                  # under a third of a second: nothing to read
        rows = r[idx]
        x = torch.tensor(np.clip(rows['v'].astype(np.float32) / 40.0, -1.0, 5.0))[None].to(o.device)   # [1, T, 17] log10 units, clipped as cwgen v2
        # ★ 12-01 in WINDOWS the length it was trained on (6 s = 1122 hops), overlapping by a quarter each side; each window's
        #   middle half is kept — the net's state never runs past what training showed it (whole 5-minute signals ran away)
        W = 1122; Q = W // 4
        if x.shape[1] <= W:
            with torch.no_grad(): lp = net(x)[0].cpu()
        else:
            parts = []
            with torch.no_grad():
                for a0 in range(0, x.shape[1], W - 2 * Q):
                    seg = net(x[:, a0:a0 + W])[0]                # [T'/…, C] at half the hop rate
                    lo = 0 if a0 == 0 else Q // 2
                    hi = seg.shape[0] if a0 + W >= x.shape[1] else seg.shape[0] - Q // 2
                    parts.append(seg[lo:hi])
                    if a0 + W >= x.shape[1]: break
            lp = torch.cat(parts, 0).cpu()
        # greedy CTC with the frame of each character, so words carry a time
        best = lp.argmax(-1).tolist(); chars = []; prev = 0
        for k, b in enumerate(best):
            if b != prev and b != 0: chars.append((ALPHABET[b - 1], int(rows['t'][min(len(rows) - 1, 2 * k)]), float(rows['rf'][min(len(rows) - 1, 2 * k)])))
            prev = b
        text = ''.join(c for c, _, _ in chars)
        texts.append(f"{sid} {rows['rf'][0]/1e3:.1f} {text}")
        words, wt = [], []
        cur = ''; t0 = None; rf0 = None
        for c, t, rf in chars + [(' ', 0, 0.0)]:
            if c == ' ':
                for cur in (unglue(cur) if cur else []):
                    words.append(cur); wt.append((t0, rf0))
                    got = identify(words)
                    if got:
                        call, how = got
                        key = (call, round(rf0 / 150))
                        copies[key].append((t0, how, rf0))
                        need = RPT_NEED if how == 'RPT' else 2 if how != 'TEST' or call in scp else 3
                        if len(copies[key]) == need:
                            spots.append((t0, call, rf0, how))
                cur = ''
            else:
                if not cur: t0, rf0 = t, rf
                cur += c
    # ★ 12-01 the server's bust judge, simplified: a spot one character off a call with MORE copies within 1 kHz (or one on
    #   MASTER.SCP when it is not) is a bust of that call — K8DXQ beside K8DX, N3ADT beside N3AD — and is dropped
    def lev1(a, b):
        if a == b or abs(len(a) - len(b)) > 1: return False
        if len(a) == len(b): return sum(x != y for x, y in zip(a, b)) == 1
        sh, lo = (a, b) if len(a) < len(b) else (b, a)
        return any(lo[:i] + lo[i + 1:] == sh for i in range(len(lo)))
    support = collections.defaultdict(int); where = collections.defaultdict(list)
    for (call, _), cs in copies.items():
        support[call] += len(cs); where[call] += [c[2] for c in cs]
    def bust(call, rf):
        for g, n in support.items():
            if g == call or not lev1(call, g): continue
            if min(abs(w - rf) for w in where[g]) > 1000: continue
            if n > support[call] or (g in scp and call not in scp): return True
        return False
    nb = len(spots); spots = [sp for sp in spots if not bust(sp[1], sp[2])]
    print(f"bust judge dropped {nb - len(spots)} spots")
    with open(o.out, 'w') as f:
        f.write('utc,call,khz,snr,how,wpm\n')
        for t, call, rf, how in sorted(spots):
            f.write(f"{time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime(t / 1000))},{call},{rf / 1e3:.1f},0,{how},0\n")
    if o.text:
        open(o.text, 'w').write('\n'.join(texts))
    print(f"{len(by)} signals, {len(spots)} spots, {len(set(s[1] for s in spots))} calls → {o.out}")


if __name__ == '__main__':
    main()
