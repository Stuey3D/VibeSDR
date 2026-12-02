#!/usr/bin/env python3
"""fit-cal.py — fit the WSPR reported SNR's calibration (kCal0, kCal1 in decoders/digimodes/wspr_decoder.cpp).

The reported figure is   snr = measured + kCal0 + kCal1 * busy
where `measured` is the definition-style estimate (track-integrated signal over the band's low-quantile floor) and
`busy` the fraction of the ±100 Hz band standing 3 dB above that floor. Both come out of
`wspr_bench wav FILE START DIAL --ref SPOTS.jsonl --cal` as lines

    C <slotUtc> <pass> <measured> <busy> <refSnr|NA> <message_with_underscores>

The reference is either the --ref receiver's own report (column 6, e.g. Stuart's UberSDR, reporter STUEY3D) or, with
--wsprlive LAT LON, the MEDIAN of other WSPRnet reporters within --km of that point for the same transmitter and slot
(pulled from wspr.live, the public ClickHouse mirror of WSPRnet).

  fit-cal.py --fit A.cal B.cal --hold C.cal [--wsprlive 51.5 -0.1 --km 300 --band 7]

Fits on --fit files (least squares, intercept + occupancy slope), reports the hold-out files' mean and spread with the
fitted constants and with the current ones (0, 0), and prints the two lines to paste into wspr_decoder.cpp. Nothing
here is fitted to another decoder's numbers — only to what reporters published.
"""
import argparse, math, statistics, sys, time, urllib.parse, urllib.request
from datetime import datetime, timezone


def read_cal(path):
    rows = []
    for line in open(path):
        if not line.startswith('C '):
            continue
        p = line.split()
        rows.append({'slot': int(float(p[1])), 'pass': int(p[2]), 'measured': float(p[3]), 'busy': float(p[4]),
                     'ref': None if p[5] == 'NA' else float(p[5]), 'msg': p[6].replace('_', ' '), 'file': path})
    return rows


def km(lat1, lon1, lat2, lon2):
    r = math.radians
    a = math.sin(r(lat2 - lat1) / 2) ** 2 + math.cos(r(lat1)) * math.cos(r(lat2)) * math.sin(r(lon2 - lon1) / 2) ** 2
    return 12742.0 * math.asin(math.sqrt(min(1.0, a)))


def wsprlive_ref(rows, lat, lon, radius, band):
    """Median SNR of nearby WSPRnet reporters per (slot, transmitter call)."""
    slots = sorted({r['slot'] for r in rows})
    out = {}
    for s in slots:
        t = datetime.fromtimestamp(s, timezone.utc).strftime('%Y-%m-%d %H:%M:%S')
        q = ("SELECT tx_sign, snr, rx_lat, rx_lon FROM wspr.rx WHERE time = '%s' AND band = %d FORMAT TSV" % (t, band))
        url = 'https://db1.wspr.live/?query=' + urllib.parse.quote(q)
        req = urllib.request.Request(url, headers={'User-Agent': 'wspr-cal-harness'})
        body = urllib.request.urlopen(req, timeout=30).read().decode()
        per = {}
        for line in body.splitlines():
            tx, snr, la, lo = line.split('\t')
            if km(lat, lon, float(la), float(lo)) <= radius:
                per.setdefault(tx, []).append(float(snr))
        for tx, v in per.items():
            out[(s, tx)] = (statistics.median(v), len(v))
        time.sleep(0.5)   # be gentle with a free public service
    return out


def fit(rows):
    xs = [r['busy'] for r in rows]
    ys = [r['ref'] - r['measured'] for r in rows]
    n = len(rows)
    mx, my = sum(xs) / n, sum(ys) / n
    sxx = sum((x - mx) ** 2 for x in xs)
    k1 = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx if sxx > 1e-9 else 0.0
    return my - k1 * mx, k1


def report(name, rows, k0, k1):
    d = [round(r['measured'] + k0 + k1 * r['busy']) - r['ref'] for r in rows]
    if not d:
        print('  %-28s no matched spots' % name); return
    print('  %-28s n=%3d  mean %+5.2f dB  sd %4.2f  within ±3 dB %3.0f %%  worst %+d'
          % (name, len(d), statistics.mean(d), statistics.pstdev(d), 100.0 * sum(abs(x) <= 3 for x in d) / len(d),
             max(d, key=abs)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--fit', nargs='+', required=True)
    ap.add_argument('--hold', nargs='*', default=[])
    ap.add_argument('--wsprlive', nargs=2, type=float, metavar=('LAT', 'LON'))
    ap.add_argument('--km', type=float, default=300)
    ap.add_argument('--band', type=int, default=7, help='wspr.live band (MHz, integer): 7, 14 …')
    a = ap.parse_args()
    fit_rows = [r for f in a.fit for r in read_cal(f)]
    hold_rows = {f: read_cal(f) for f in a.hold}
    if a.wsprlive:
        allr = fit_rows + [r for v in hold_rows.values() for r in v]
        ref = wsprlive_ref(allr, a.wsprlive[0], a.wsprlive[1], a.km, a.band)
        for r in allr:
            hit = ref.get((r['slot'], r['msg'].split()[0].strip('<>')))
            r['ref'] = hit[0] if hit else None
    fit_rows = [r for r in fit_rows if r['ref'] is not None]
    if len(fit_rows) < 15:
        sys.exit('only %d matched spots to fit on — need at least 15' % len(fit_rows))
    k0, k1 = fit(fit_rows)
    print('fitted on %d spots: kCal0 = %+.2f dB, kCal1 = %+.2f dB per unit busy' % (len(fit_rows), k0, k1))
    report('fit set, fitted', fit_rows, k0, k1)
    report('fit set, current (0, 0)', fit_rows, 0.0, 0.0)
    for f, rows in hold_rows.items():
        rows = [r for r in rows if r['ref'] is not None]
        report('hold %s, fitted' % f.split('/')[-1], rows, k0, k1)
        report('hold %s, current' % f.split('/')[-1], rows, 0.0, 0.0)
    print('\nconstexpr double kCal0 = %.2f;\nconstexpr double kCal1 = %.2f;' % (k0, k1))


if __name__ == '__main__':
    main()
