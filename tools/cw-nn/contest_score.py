#!/usr/bin/env python3
"""contest_score.py — ★ V12 2026-12-02 (v8) score spot CSVs (eval_kiq.py / kiq-cw-replay) on MadPsy's CQ WW 20 m recording.

The same judgement as the session's fullscore.py/kiqscore.py (reference: the 20 m cluster spots and M9PSY's own spots for the
42-minute window), plus one step: an UNTRACED call (not in either reference, not one character off a good call nearby) is looked
up in the whole-weekend cluster archive (all bands, 48 h, bust-flagged spots excluded) — seen ≥ 3 times there = a real active
station (the 12-01 lesson: most "untraced" calls were real), otherwise it is counted as WRONG.

  python3 contest_score.py --ref-cl ref-cl.csv --ref-m9 ref-m9.csv --archive ~/VibeSDR-test-audio/m9psy-cw/reference/cqww-cw-2026 \
      name1 a.csv name2 b.csv …
Columns: calls, correct (refs), + archive-real, busts, wrong (untraced, not in the archive), accuracy, M9PSY's calls found.
"""
import argparse, csv, glob, gzip, collections, os, pickle


def lev1(a, b):
    if a == b or abs(len(a) - len(b)) > 1: return False
    if len(a) == len(b): return sum(x != y for x, y in zip(a, b)) == 1
    s, l = (a, b) if len(a) < len(b) else (b, a)
    return any(l[:i] + l[i + 1:] == s for i in range(len(l)))


def archive_counts(path):
    cache = os.path.join(path, '.calls.pkl')
    if os.path.exists(cache): return pickle.load(open(cache, 'rb'))
    c = collections.Counter()
    for f in sorted(glob.glob(os.path.join(path, '*.gz'))):
        with gzip.open(f, 'rt') as fh:
            hdr = next(fh).rstrip().split(','); bi = hdr.index('bust'); ci = hdr.index('call')
            for l in fh:
                p = l.rstrip().split(',')
                if len(p) > bi and not p[bi]: c[p[ci].upper()] += 1
    try: pickle.dump(c, open(cache, 'wb'))
    except OSError: pass
    return c


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ref-cl', required=True); ap.add_argument('--ref-m9', required=True); ap.add_argument('--archive', required=True)
    ap.add_argument('runs', nargs='+')
    o = ap.parse_args()
    cl = [r for r in csv.DictReader(open(o.ref_cl)) if r.get('band') == '20' and 14000 <= float(r['khz']) <= 14090]
    good = collections.defaultdict(list)
    for r in cl:
        if not r['bust']: good[r['call'].upper()].append(float(r['khz']))
    clbust = set(r['call'].upper() for r in cl if r['bust'])
    m9 = set(r['callsign'].upper() for r in csv.DictReader(open(o.ref_m9)) if r['band'] == '20m' and 14000000 <= float(r['frequency']) <= 14090000)
    arc = archive_counts(o.archive)
    print(f"{'run':16} {'calls':>5} {'ok':>4} {'+arc':>4} {'bust':>4} {'wrong':>5} {'acc %':>6}  M9PSY's {len(m9)}")
    for name, f in zip(o.runs[::2], o.runs[1::2]):
        calls = {}
        for r in csv.DictReader(open(f)): calls.setdefault(r['call'].upper(), float(r['khz']))
        ok = ar = bust = wrong = 0; bl, wl = [], []
        for c, k in calls.items():
            if c in good or c in m9: ok += 1; continue
            near = [g for g, fs in good.items() if lev1(c, g) and min(abs(x - k) for x in fs) <= 1.0]
            if near or c in clbust: bust += 1; bl.append(c); continue
            if arc.get(c, 0) >= 3: ar += 1; continue
            wrong += 1; wl.append(c)
        n = max(1, len(calls)); cov = len(m9 & set(calls))
        print(f"{name:16} {len(calls):5d} {ok:4d} {ar:4d} {bust:4d} {wrong:5d} {100 * (ok + ar) / n:6.1f}  {cov:3d} ({100 * cov / len(m9):.0f} %)"
              f"   busts {bl[:6]} wrong {wl[:8]}")


if __name__ == '__main__':
    main()
