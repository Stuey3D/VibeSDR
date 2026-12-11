#!/usr/bin/env python3
"""newcheck.py — hfdl-gain (12-11): every LPDU a variant decoded that the baseline did not, with its plausibility and
whether the same aircraft is CORROBORATED elsewhere: the baseline's own decodes of the same recordings, dumphfdl's, or
the Air's live HFDL aircraft table (snapshots of /addon/hfdl/aircraft taken while recording).

  newcheck.py --base b1.jsonl … --var v1.jsonl … [--dh d1.json …] [--air DIR] [-v]
"""
import argparse, collections, glob, json, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import compare


def ids(m):
    out = set()
    if m['icao']: out.add('I:' + m['icao'])
    if m['flight']: out.add('F:' + m['flight'])
    if m['reg']: out.add('R:' + m['reg'])
    return out


def plausible(m):
    why = []
    if m['flight'] and not re.fullmatch(r'[A-Z0-9]{2,7}', m['flight']): why.append('flight ' + repr(m['flight']))
    if m['reg'] and not re.fullmatch(r'[A-Z0-9-]{3,8}', m['reg']): why.append('reg ' + repr(m['reg']))
    if m['down'] and not (1 <= m['dst'] <= 17): why.append(f'gs {m["dst"]}')
    return why


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base', nargs='+', required=True); ap.add_argument('--var', nargs='+', required=True)
    ap.add_argument('--dh', nargs='*', default=[]); ap.add_argument('--air'); ap.add_argument('-v', action='store_true')
    o = ap.parse_args()
    # per file pair (same recording) find the variant's extra LPDUs, timed
    extra = []
    allbase = []
    for b, v in zip(o.base, o.var):
        A = compare.ours(b); B = compare.ours(v); allbase += A
        used = set()
        for m in B:
            hit = next((i for i, x in enumerate(A) if i not in used and compare.key(x) == compare.key(m) and abs(x['t'] - m['t']) < 3), None)
            if hit is None: extra.append((os.path.basename(v), m))
            else: used.add(hit)
    dhm = [m for p in o.dh for m in compare.dh(p)]
    known = set(); links = set()
    for m in allbase + dhm:
        known |= ids(m)
        if m['down'] and m['src'] != 255: links.add((m['khz'], m['dst'], m['src']))
    air = set()
    if o.air:
        for p in glob.glob(os.path.join(o.air, '*.json')):
            try:
                for r in json.load(open(p)):
                    for k, pre in (('icao', 'I:'), ('flight', 'F:'), ('reg', 'R:')):
                        if r.get(k): air.add(pre + r[k].strip('\x00 ').lstrip('.').upper())
            except Exception: pass
    cls = collections.Counter(); bad = 0
    for f, m in extra:
        I = ids(m); p = plausible(m)
        if p: bad += 1
        if I & known: c = 'same aircraft decoded elsewhere (base/dumphfdl)'
        elif I & air: c = "in the Air's live HFDL table"
        elif m['down'] and (m['khz'], m['dst'], m['src']) in links: c = 'same link (freq, GS, aircraft id) decoded elsewhere'
        elif not I: c = 'no id carried'
        else: c = 'NOT corroborated'
        cls[c] += 1
        if o.v or c == 'NOT corroborated' or p:
            print(f'  {f} t={m["t"]:.1f} {compare.key(m)} → {c}{"  IMPLAUSIBLE: " + ", ".join(p) if p else ""}')
    print(f'{len(extra)} extra LPDUs: {dict(cls)}; implausible {bad}')


if __name__ == '__main__':
    main()
