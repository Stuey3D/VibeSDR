#!/usr/bin/env python3
"""cw-compare-m9.py — ★★ V12 2026-11-30 LIVE CW comparison: this VibeServer's CW spots against another skimmer's own spot
history (an UberSDR's /api/cwskimmer/spots/csv — every spot, its exact time and frequency, no PSK Reporter thinning).

Stuart: "keep monitoring ours with m9psy and figure out why we arent reporting anywhere near as many" (and "yes, run it
now" for M9PSY's public feed). Ours comes from our own message log (/vibeserver/digimsgs.json, CW spots — not the
skimmer's over text), on this machine; theirs from ONE small HTTP request every 5 minutes (the last 30 minutes as CSV,
lighter than their map page left open).

Every cycle it keeps every spot (de-duplicated) in <out>/spots.json and writes <out>/summary.txt:
  · per 30-minute window: distinct call+band each side spotted, both, and the share of each side's the other also has;
  · shared signals (±--hz, ±--sec): same call or not — the disagreements listed (a bust on one side, or two stations);
  · per band for the last 2 hours.
Windows are labelled so a rules change (VIBE_CW_RULES) can be read off by time.

  python3 cw-compare-m9.py --ours http://127.0.0.1:48001 --theirs https://m9psy.tunnel.ubersdr.org --out ~/cw-m9
"""
import argparse, csv, io, json, os, time, urllib.request, collections, calendar

UA = "VibeSDR-cw-compare/1.0 (+https://vibesdr.net)"


def get(url, timeout=60):
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": UA}), timeout=timeout) as r:
        return r.read()


def band(hz):
    for lo, hi, b in [(1.8e6, 2e6, '160'), (3.5e6, 4e6, '80'), (5.25e6, 5.45e6, '60'), (7e6, 7.3e6, '40'),
                      (10.1e6, 10.15e6, '30'), (14e6, 14.35e6, '20'), (18.068e6, 18.168e6, '17'), (21e6, 21.45e6, '15'),
                      (24.89e6, 24.99e6, '12'), (28e6, 29.7e6, '10')]:
        if lo <= hz <= hi:
            return b
    return '?'


def theirs(base, now):
    frm = now - 1800
    day = time.strftime('%Y-%m-%d', time.gmtime(frm))
    to_day = time.strftime('%Y-%m-%d', time.gmtime(now))
    q = f"{base}/api/cwskimmer/spots/csv?date={day}" + (f"&to_date={to_day}" if to_day != day else "") + f"&from_ts={frm}&to_ts={now}"
    out = []
    for row in csv.DictReader(io.StringIO(get(q).decode('utf-8', 'replace'))):
        try:
            t = calendar.timegm(time.strptime(row['timestamp'], '%Y-%m-%dT%H:%M:%SZ'))
            out.append({'call': row['callsign'].upper(), 'hz': float(row['frequency']), 't': t, 'snr': row.get('snr'),
                        'how': row.get('comment', '')})
        except (KeyError, ValueError):
            pass
    return out


def ours(base, now):
    j = json.loads(get(f"{base}/vibeserver/digimsgs.json?window=1800&max=1500"))
    out = []
    for m in j.get('msgs', []):
        if m.get('mode') != 'CW' or m.get('how') == 'TEXT':
            continue
        out.append({'call': m['call'].upper(), 'hz': float(m.get('hz') or 0), 't': int(m['t']), 'snr': m.get('snr'),
                    'how': m.get('how', '')})
    return out


def summary(st, hz_tol, sec_tol, now):
    A, B = list(st['ours'].values()), list(st['theirs'].values())
    if not A or not B:
        return f"waiting ({len(A)} ours, {len(B)} theirs)\n"
    t0 = max(min(r['t'] for r in A), min(r['t'] for r in B))
    lines = [f"since {time.strftime('%H:%M', time.gmtime(t0))} UTC — ours {sum(1 for r in A if r['t'] >= t0)} spots, "
             f"M9PSY {sum(1 for r in B if r['t'] >= t0)}"]
    lines.append("window (UTC)   ours  M9PSY  both   ours-also-M9PSY  M9PSY-also-ours")
    w = (t0 // 1800) * 1800
    while w < now:
        a = {(r['call'], band(r['hz'])) for r in A if w <= r['t'] < w + 1800}
        b = {(r['call'], band(r['hz'])) for r in B if w <= r['t'] < w + 1800}
        if a or b:
            both = len(a & b)
            lines.append(f"{time.strftime('%H:%M', time.gmtime(w))}–{time.strftime('%H:%M', time.gmtime(w + 1800))}  "
                         f"{len(a):5d} {len(b):6d} {both:5d}   {100 * both / len(a) if a else 0:13.0f} %  {100 * both / len(b) if b else 0:13.0f} %")
        w += 1800
    # shared signals: same call?
    used = set(); agree = 0; diff = []
    for x in sorted(A, key=lambda r: r['t']):
        if x['t'] < t0:
            continue
        best = None
        for i, y in enumerate(B):
            if i in used or abs(x['hz'] - y['hz']) > hz_tol or abs(x['t'] - y['t']) > sec_tol:
                continue
            if y['call'] == x['call']:
                best = (i, True); break
            if best is None:
                best = (i, False)
        if best is None:
            continue
        used.add(best[0])
        if best[1]:
            agree += 1
        else:
            y = B[best[0]]
            diff.append(f"  {x['hz'] / 1e3:9.1f} kHz {time.strftime('%H:%M', time.gmtime(x['t']))}  ours {x['call']:<11} M9PSY {y['call']}")
    n = agree + len(diff)
    lines.append(f"shared signals (±{hz_tol} Hz, ±{sec_tol} s): {n}, same call {agree} ({100 * agree / n if n else 0:.1f} %), different {len(diff)}")
    lines += diff[-30:]
    lines.append("last 2 h by band — distinct calls  ours / M9PSY / both")
    for bd in ('160', '80', '60', '40', '30', '20', '17', '15', '12', '10'):
        a = {r['call'] for r in A if band(r['hz']) == bd and r['t'] >= now - 7200}
        b = {r['call'] for r in B if band(r['hz']) == bd and r['t'] >= now - 7200}
        if a or b:
            lines.append(f"  {bd:>3} m  {len(a):4d} / {len(b):4d} / {len(a & b):4d}")
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--ours', default='http://127.0.0.1:48001')
    ap.add_argument('--theirs', default='https://m9psy.tunnel.ubersdr.org')
    ap.add_argument('--out', required=True)
    ap.add_argument('--hz', type=int, default=600); ap.add_argument('--sec', type=int, default=180)
    ap.add_argument('--every', type=int, default=300)
    o = ap.parse_args()
    os.makedirs(o.out, exist_ok=True)
    path = os.path.join(o.out, 'spots.json')
    try:
        st = json.load(open(path))
    except (OSError, ValueError):
        st = {'ours': {}, 'theirs': {}}
    every = max(300, o.every)   # ★ never more than one request to their server every 5 minutes
    while True:
        now = int(time.time())
        for side, fn, base in (('ours', ours, o.ours), ('theirs', theirs, o.theirs)):
            try:
                for r in fn(base, now):
                    st[side][f"{r['call']}|{int(r['hz'])}|{r['t']}"] = r
            except Exception as e:  # noqa: BLE001 — a failed fetch waits for the next cycle
                print(f"{time.strftime('%H:%M:%S')} {side}: {e}", flush=True)
        # keep 48 hours
        for side in ('ours', 'theirs'):
            st[side] = {k: v for k, v in st[side].items() if v['t'] >= now - 172800}
        tmp = path + '.tmp'
        json.dump(st, open(tmp, 'w')); os.replace(tmp, path)
        s = summary(st, o.hz, o.sec, now)
        with open(os.path.join(o.out, 'summary.txt'), 'w') as f:
            f.write(time.strftime('%Y-%m-%d %H:%M UTC\n', time.gmtime(now)) + s)
        print(time.strftime('%H:%M:%S'), s.splitlines()[0], flush=True)
        time.sleep(every)


if __name__ == '__main__':
    main()
