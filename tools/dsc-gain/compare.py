#!/usr/bin/env python3
"""compare.py — the shipped decoder against a variant on the same recordings (dsc-gain; docs/v12/DSC-GAIN.md).

  compare.py BASE.tsv VARIANT.tsv [--live DIR] [--ref REF.tsv] [--periods "label:t0:t1,…"]

Each .tsv is dscgain's stdout. A call is (file, end time, symbols); two decodes are the same call when the file and
symbols match and the times are within 3 s. Per period: calls, unique MMSIs (caller and called), both per hour. Then
every EXTRA (variant only) and every LOST call, each extra with its corroboration:
  coast   — an MMSI in it is a coast station of the IMO GMDSS master plan / ITU List IV (vibe_dsc_coast_table.h)
  seen    — an MMSI in it was decoded by the BASE decoder in some other call (any channel, any hour)
  live    — an MMSI in it is in the Air's own live DSC log (snapshots of /vibeserver/gallery/dsc-coast.json)
  ref     — the reference decoder (OpenWebRX+'s csdr chain) decoded the same caller/called pair
"""
import argparse, glob, json, os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
COAST = set(re.findall(r'\{ "(\d{9})"', open(os.path.join(HERE, '../../android/app/src/main/cpp/vibe_dsc_coast_table.h')).read()))


def load(p):
    out = []
    for line in open(p):
        f = line.rstrip('\n').split('\t')
        if len(f) < 14: continue
        out.append(dict(file=f[0], at=float(f[1]), utc=float(f[2]), khz=float(f[3]), check=int(f[4]), corr=int(f[5]),
                        q=float(f[6]), self=f[10], addr=f[11], syms=f[12], line=f[13]))
    return out


def mmsis(c):
    return {m for m in (c['self'], c['addr']) if m}


def match(a, B):
    for b in B:
        if b['file'] == a['file'] and b['syms'] == a['syms'] and abs(b['at'] - a['at']) < 3: return b
    return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('base'); ap.add_argument('var')
    ap.add_argument('--live'); ap.add_argument('--ref'); ap.add_argument('--periods', default='')
    ap.add_argument('--quiet', action='store_true')
    o = ap.parse_args()
    A, B = load(o.base), load(o.var)
    live = set()
    if o.live:
        for p in glob.glob(os.path.join(o.live, '*.json')):
            try: d = json.load(open(p))
            except Exception: continue
            for s in d.get('stations', []):
                live.add(s['mmsi'])
                for r in s.get('recent', []): live.update(re.findall(r'\b(\d{9})\b', r.get('line', '')))
            for k in ('ships', 'shipsAll'):
                v = d.get(k); v = v if isinstance(v, list) else []
                for s in v:
                    if isinstance(s, dict) and s.get('mmsi'): live.add(s['mmsi'])
    ref = []
    if o.ref and os.path.exists(o.ref):
        for line in open(o.ref):
            try: j = json.loads(line.split('\t', 1)[1])
            except Exception: continue
            if j.get('src'): ref.append((line.split('\t')[0], j.get('src'), j.get('dst')))
    periods = [(p.split(':')[0], float(p.split(':')[1]), float(p.split(':')[2])) for p in o.periods.split(',') if p] or [('all', 0, 1e12)]
    print('period\thours\tbase calls/h\tvar calls/h\tbase MMSI/h\tvar MMSI/h\textra\tlost\textra MMSIs (new to the period)')
    for name, t0, t1 in periods:
        a = [c for c in A if t0 <= c['utc'] < t1]; b = [c for c in B if t0 <= c['utc'] < t1]
        if not a and not b: continue
        hrs = (t1 - t0) / 3600 if t1 < 1e11 else 1
        ma = set().union(*[mmsis(c) for c in a]) if a else set(); mb = set().union(*[mmsis(c) for c in b]) if b else set()
        ex = [c for c in b if not match(c, a)]; lo = [c for c in a if not match(c, b)]
        print(f'{name}\t{hrs:.2f}\t{len(a)/hrs:.1f}\t{len(b)/hrs:.1f}\t{len(ma)/hrs:.1f}\t{len(mb)/hrs:.1f}\t{len(ex)}\t{len(lo)}\t{len(mb - ma)}')
    if o.quiet: return
    seenA = {}
    for c in A:
        for m in mmsis(c): seenA.setdefault(m, []).append(c)
    print('\nEXTRA (variant only):')
    for c in B:
        if match(c, A): continue
        why = []
        ms = mmsis(c)
        if ms & COAST: why.append('coast ' + ','.join(sorted(ms & COAST)))
        other = [m for m in ms if any(x['syms'] != c['syms'] or abs(x['utc'] - c['utc']) > 60 for x in seenA.get(m, []))]
        if other: why.append('seen ' + ','.join(sorted(other)))
        if ms & live: why.append('live ' + ','.join(sorted(ms & live)))
        if any(r[1] in ms and r[2] in ms for r in ref): why.append('ref')
        print(f"  {c['file']}\t{c['at']:.1f}\tcheck {c['check']} corr {c['corr']} q {c['q']:.2f}\t{c['line']}\t[{'; '.join(why) or 'UNCORROBORATED'}]")
    print('\nLOST (base only):')
    for c in A:
        if not match(c, B): print(f"  {c['file']}\t{c['at']:.1f}\t{c['line']}")


if __name__ == '__main__':
    main()
