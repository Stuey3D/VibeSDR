#!/usr/bin/env python3
"""ab.py OURS.txt THEIRS.feed [T0 T1] — slot by slot, message by message: ours (ft8nn decode) against UberSDR's own feed."""
import sys, json, re, collections
def norm(m): return ' '.join('<H>' if x.startswith('<') else x for x in re.sub(r'\s+\?.*$', '', m).split())
def ours(p):
    P = collections.defaultdict(dict)
    for l in open(p):
        q = l.split(None, 6)
        if q and q[0] == 'D' and len(q) == 7: P[round(float(q[1]))][norm(q[6].strip())] = (int(q[3]), float(q[5]), q[2], float(q[4]))
    return P
def feed(p):
    P = collections.defaultdict(dict)
    for l in open(p, errors='ignore'):
        if not l.startswith('data: {"type":"spot"') or '"FT8"' not in l: continue
        try: s = json.loads(l[6:])
        except ValueError: continue
        P[round(s['t'])][norm(s['message'])] = (s['snr'], s['freq_hz'] - s['dial_hz'], s['call'], s.get('dt', 0))
    return P
def match(a, b):
    """messages of a found in b: same text, a hash matching whatever the other side resolved it to"""
    bs = [x.split() for x in b]; r = set()
    for m in a:
        if m in b: r.add(m); continue
        t = m.split()
        if any(len(u) == len(t) and all(x == y or '<H>' in (x, y) for x, y in zip(t, u)) for u in bs): r.add(m)
    return r
def compare(A, B, slots):
    na = sum(len(A[s]) for s in slots); nb = sum(len(B[s]) for s in slots)
    ma = sum(len(match(A[s], B[s])) for s in slots); mb = {s: match(B[s], A[s]) for s in slots}
    miss = [(s, m, B[s][m]) for s in slots for m in B[s] if m not in mb[s]]
    return na, nb, na - ma, miss
if __name__ == '__main__':
    A, B = ours(sys.argv[1]), feed(sys.argv[2])
    sl = sorted(set(A) & set(B))[1:-1]
    na, nb, oo, miss = compare(A, B, sl)
    print(f'{len(sl)} slots: ours {na}, theirs {nb} → {na / nb:.3f}; ours-only {oo}, theirs-only {len(miss)}')
    print('  missed by their SNR', sorted(collections.Counter(max(-25, min(5, x[2][0] // 5 * 5)) for x in miss).items()))
