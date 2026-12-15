#!/usr/bin/env python3
"""headroom.py BASE START_UTC — ours (live / noap / max) vs jt9 -d 3 with AP off, slot by slot, message by message.
A hashed call matches resolved or not (<H>). jt9's AP-tagged lines (a1…a7) are dropped = AP off."""
import sys, re, calendar, time, collections, statistics as st

base, t0 = sys.argv[1], float(sys.argv[2])
day = time.strftime('%Y-%m-%d', time.gmtime(t0))
GRID = re.compile(r'^[A-R]{2}\d\d$')
TOK = re.compile(r'^(R?[-+]\d\d|[A-R]{2}\d\d|RRR|RR73|73|CQ|DE|QRZ|DX|TEST|POTA|<H>|\?)$')


def norm(m):
    return ' '.join('<H>' if x.startswith('<') else x for x in m.split())


def ours(p):
    per = collections.defaultdict(dict)
    for ln in open(p):
        q = ln.split(None, 6)
        if q and q[0] == 'D' and len(q) == 7: per[float(q[1])][norm(q[6].strip())] = (int(q[3]), q[2])
    return per


def jt9(p):
    per = collections.defaultdict(dict); ap = 0
    for l in open(p):
        m = re.match(r'^(\d{6})\s+(-?\d+)\s+(-?[\d.]+)\s+(\d+)\s+~\s+(.*?)\s*$', l)
        if not m: continue
        hh, snr, dt, hz, msg = m.groups()
        if re.search(r'\sa\d$', msg): ap += 1; continue
        msg = re.sub(r'\s+\?$', '', msg).strip()
        t = calendar.timegm(time.strptime(day + ' ' + hh, '%Y-%m-%d %H%M%S'))
        per[float(t)][norm(msg)] = (int(snr), '')
    return per, ap


def senders(per):
    s = set()
    for d in per.values():
        for m in d:
            t = m.split()
            if not t: continue
            if t[0] == 'CQ': t = t[1:] if len(t) <= 3 else t[2:]
            c = t[1] if len(t) > 1 and t[0] != 'CQ' else (t[0] if t else None)
            if c and not TOK.match(c): s.add(c)
    return s


J, jap = jt9(base + '.jt9raw')
R = {p: ours(f'{base}.{p}.txt') for p in ('live', 'noap', 'max')}
slots = sorted(set(J) | set().union(*[set(x) for x in R.values()]))
cpu = open(base + '.jt9.err').read().strip().splitlines()[-1] if True else ''
print(f'== {base.split("/")[-1]}: {len(slots)} slots with a decode   ({cpu}; jt9 AP lines dropped: {jap})')
nj = sum(len(d) for d in J.values())
print(f'   {"":22s} {"decodes":>8s} {"/slot":>6s} {"both":>6s} {"ours-only":>9s} {"jt9-only":>8s} {"senders":>8s}')
print(f'   {"jt9 -d 3, AP off":22s} {nj:8d} {nj / max(len(slots), 1):6.1f} {"":6s} {"":9s} {"":8s} {len(senders(J)):8d}')
for p, O in R.items():
    n = sum(len(d) for d in O.values())
    both = sum(len(set(O.get(s, {})) & set(J.get(s, {}))) for s in slots)
    oo = n - both; jo = nj - both
    ms = re.search(r'([\d.]+) ms/slot', open(f'{base}.{p}.err').read())
    print(f'   {"ours " + p:22s} {n:8d} {n / max(len(slots), 1):6.1f} {both:6d} {oo:9d} {jo:8d} {len(senders(O)):8d}   {ms.group(1) if ms else "?"} ms/slot')
# what jt9 got that our LIVE decoder did not: by jt9's SNR
miss = [J[s][m][0] for s in slots for m in J.get(s, {}) if m not in R['live'].get(s, {})]
got = [J[s][m][0] for s in slots for m in J.get(s, {}) if m in R['live'].get(s, {})]
if miss:
    b = collections.Counter(min(max((x + 25) // 5 * 5 - 25, -25), 0) for x in miss)
    print(f'   jt9-only vs live by jt9 SNR: ' + '  '.join(f'{k:+d}..: {b[k]}' for k in sorted(b)) +
          f'   (median {st.median(miss)} dB; matched median {st.median(got) if got else "?"} dB)')
