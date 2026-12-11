#!/usr/bin/env python3
"""report.py — hfdl-gain (12-11): the table for docs/v12/HFDL-GAIN.md from process.sh's results. Per recording period
(the three bands recorded together): CRC-good LPDUs and unique named aircraft for dumphfdl, our decoder as shipped
(base) and with the gains (a variant), their unions; per hour; where our misses against dumphfdl sit.

  report.py [--res DIR] [--var detm3]
"""
import argparse, collections, glob, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare


def timed_union(a, b):
    """a ∪ b, an LPDU of b counted only if a has no same-key LPDU within 3 s."""
    out = list(a); used = set()
    for m in b:
        hit = next((i for i, x in enumerate(a) if i not in used and compare.key(x) == compare.key(m) and abs(x['t'] - m['t']) < 3), None)
        if hit is None: out.append(m)
        else: used.add(hit)
    return out


def why(ours_path, ours, dhm):
    recs = [json.loads(l) for l in open(ours_path) if '"b":1' in l or '"a":1' in l]
    cls = collections.Counter()
    for m in dhm:
        if any(compare.key(x) == compare.key(m) and abs(x['t'] - m['t']) < 3 for x in ours): continue
        near = [r for r in recs if int(r['khz']) == m['khz'] and abs(r['t'] - m['t']) < 2.5]
        if not near: cls['not detected'] += 1; continue
        r = min(near, key=lambda r: abs(r['t'] - m['t']))
        if 'a' in r: cls['preamble rejected'] += 1
        elif r['kind'] == 1 or (r['kind'] == 3 and r['lok'] == r['lall']): cls['other'] += 1
        else: cls['synced, failed CRC'] += 1
    return cls


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--res', default='/Users/stuey3d/vibesdr-ml/hfdl/results'); ap.add_argument('--var', default='detm3')
    ap.add_argument('--base', default='base'); ap.add_argument('--sw', default='sw')   # hfdl-gain2: base = the merged decoder (detm3), sw2
    o = ap.parse_args()
    periods = collections.defaultdict(list)
    for p in sorted(glob.glob(os.path.join(o.res, 'in', '*.json'))):
        meta = json.load(open(p)); n = os.path.basename(p)[:-5]
        periods[int(meta['start'] // 600)].append(n)   # bands started within the same 10 min = one period
    T = collections.Counter(); allA = collections.defaultdict(list); whyB = collections.Counter(); whyV = collections.Counter()
    print('| period (UTC) | h | bands | dumphfdl LPDUs / aircraft | ours as shipped | ours + gains | shipped ∪ dumphfdl | gains ∪ dumphfdl |')
    print('|---|---|---|---|---|---|---|---|')
    for k in sorted(periods):
        names = periods[k]
        sets = collections.defaultdict(list); dur = 0
        for n in names:
            sw = os.path.join(o.res, o.sw, n)
            if not os.path.exists(f'{sw}.{o.base}.jsonl') or not os.path.exists(f'{sw}.{o.var}.jsonl'): continue
            base = compare.ours(f'{sw}.{o.base}.jsonl'); var = compare.ours(f'{sw}.{o.var}.jsonl')
            dh = compare.dh(os.path.join(o.res, 'dh', n + '.json'))
            for l in open(f'{sw}.{o.base}.jsonl'):
                if '"sum":1' in l: dur = max(dur, json.loads(l)['sec'])
            sets['dh'] += dh; sets['base'] += base; sets['var'] += var
            sets['bu'] += timed_union(base, dh); sets['vu'] += timed_union(var, dh)
            whyB.update(why(f'{sw}.{o.base}.jsonl', base, dh)); whyV.update(why(f'{sw}.{o.var}.jsonl', var, dh))
        if not sets: continue
        h = dur / 3600
        row = []
        for s in ('dh', 'base', 'var', 'bu', 'vu'):
            A, _ = compare.aircraft(sets[s]); T[s + 'L'] += len(sets[s]); T[s + 'A'] += len(A); allA[s] += sets[s]
            row.append(f'{len(sets[s])} / {len(A)}')
        T['h'] += h
        import time as _t
        lab = _t.strftime('%H:%M', _t.gmtime(k * 600))
        print(f'| {lab} | {h:.2f} | {",".join(n.split("-")[0] for n in names)} | ' + ' | '.join(row) + ' |')
    print(f'| **all** | {T["h"]:.2f} | | ' + ' | '.join(f'{T[s + "L"]} / {T[s + "A"]}' for s in ('dh', 'base', 'var', 'bu', 'vu')) + ' |')
    print(f'| **per hour** | | | ' + ' | '.join(f'{T[s + "L"] / T["h"]:.0f} / {T[s + "A"] / T["h"]:.1f}' for s in ('dh', 'base', 'var', 'bu', 'vu')) + ' |')
    print('aircraft = unique named aircraft within a period, summed over periods')
    print('dumphfdl-only LPDUs, what OUR SHIPPED decoder did with each:', dict(whyB))
    print(f'dumphfdl-only LPDUs, what ours + gains ({o.var}) did with each:', dict(whyV))


if __name__ == '__main__':
    main()
