#!/usr/bin/env python3
"""cw-compare-pskr.py — ★★ V12 2026-11-30 a LIVE CW / RTTY accuracy comparison between two receivers, through PSK Reporter.

Stuart: "we can live compare ours to m9psy ubersdr server" (after MadPsy: "I wouldn't be sending CW and rtty spots unless
you're sure they're highly accurate"). Both receivers report CW and RTTY to PSK Reporter. Where both heard the SAME signal
(frequency within --hz, time within --sec) the calls should match; a disagreement is a bust on one side, or a frequency
coincidence. Signals only one side heard are counted but are NOT errors: the receivers are hundreds of km apart.

Rules kept: PSK Reporter's retrieve API is asked ONCE per 5 minutes from this address, the two receivers in turn (each every
10 minutes, 30 minutes of history a query — a 429 came back when both were asked together),
with an identifying User-Agent and appcontact; nothing is sent anywhere else.

  python3 scripts/cw-compare-pskr.py --a STUEY3D-VSDRTEST --b M9PSY --out <dir>     (runs until stopped)
  python3 scripts/cw-compare-pskr.py --report <dir>                                  (the tally so far)
Writes <dir>/reports.json (every report seen, de-duplicated) and <dir>/summary.txt (re-written every cycle).
"""
import argparse, json, os, sys, time, urllib.request, xml.etree.ElementTree as ET

API = "https://retrieve.pskreporter.info/query"
UA = "VibeSDR-cw-compare/1.0 (+https://vibesdr.net)"
MODES = ("CW", "RTTY")


def fetch(call, since_s):
    q = f"{API}?receiverCallsign={call}&flowStartSeconds=-{since_s}&rronly=1&appcontact=vibesdr"
    req = urllib.request.Request(q, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=60) as r:
        root = ET.fromstring(r.read())
    out = []
    for e in root.iter("receptionReport"):
        m = (e.get("mode") or "").upper()
        if m not in MODES:
            continue
        try:
            out.append({"call": (e.get("senderCallsign") or "").upper(), "hz": int(e.get("frequency") or 0),
                        "t": int(e.get("flowStartSeconds") or 0), "mode": m, "snr": e.get("sNR")})
        except ValueError:
            pass
    return out


def load(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {"a": {}, "b": {}, "names": {}}


def save(path, st):
    tmp = path + ".tmp"
    with open(tmp, "w") as f:
        json.dump(st, f)
    os.replace(tmp, path)


def tally(st, hz_tol, sec_tol):
    A = list(st["a"].values()); B = list(st["b"].values())
    na, nb = st["names"].get("a", "A"), st["names"].get("b", "B")
    # the overlap window: only reports both receivers could have made (both were running)
    if not A or not B:
        return f"waiting for reports ({len(A)} from {na}, {len(B)} from {nb})\n"
    lo = max(min(r["t"] for r in A), min(r["t"] for r in B))
    hi = min(max(r["t"] for r in A), max(r["t"] for r in B))
    A = [r for r in A if lo - sec_tol <= r["t"] <= hi + sec_tol]
    B = [r for r in B if lo - sec_tol <= r["t"] <= hi + sec_tol]
    lines = [f"window {time.strftime('%H:%M', time.gmtime(lo))}–{time.strftime('%H:%M', time.gmtime(hi))} UTC"
             f"  ({na}: {len(A)} reports, {nb}: {len(B)})"]
    for mode in MODES:
        a = [r for r in A if r["mode"] == mode]; b = [r for r in B if r["mode"] == mode]
        used = set(); agree = 0; diff = []
        for x in a:
            best = None
            for i, y in enumerate(b):
                if i in used or abs(x["hz"] - y["hz"]) > hz_tol or abs(x["t"] - y["t"]) > sec_tol:
                    continue
                if y["call"] == x["call"]:
                    best = (i, True); break
                if best is None:
                    best = (i, False)
            if best is None:
                continue
            used.add(best[0])
            if best[1]:
                agree += 1
            else:
                y = b[best[0]]
                diff.append(f"  {mode} {x['hz']/1e3:9.1f} kHz {time.strftime('%H:%M', time.gmtime(x['t']))}  "
                            f"{na}: {x['call']:<12} {nb}: {y['call']}")
        pairs = agree + len(diff)
        pct = f"{100.0 * agree / pairs:.1f} %" if pairs else "—"
        lines.append(f"{mode}: {pairs} shared signals, {agree} same call ({pct}), {len(diff)} different; "
                     f"only {na}: {len(a) - pairs}, only {nb}: {len(b) - len(used)}")
        lines += diff[-40:]
    return "\n".join(lines) + "\n"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--a", default="STUEY3D-VSDRTEST"); ap.add_argument("--b", default="M9PSY")
    ap.add_argument("--out", default=""); ap.add_argument("--report", default="")
    ap.add_argument("--hz", type=int, default=1000); ap.add_argument("--sec", type=int, default=180)
    ap.add_argument("--every", type=int, default=300)
    o = ap.parse_args()
    d = o.report or o.out
    if not d:
        ap.error("--out or --report")
    os.makedirs(d, exist_ok=True)
    path = os.path.join(d, "reports.json")
    st = load(path)
    if o.report:
        sys.stdout.write(tally(st, o.hz, o.sec)); return
    st["names"] = {"a": o.a.upper(), "b": o.b.upper()}
    every = max(300, o.every)   # ★ PSK Reporter: ONE query per 5 minutes from this address (a 429 otherwise)
    turn = 0
    while True:
        # ★ one receiver a cycle, alternating — each every 10 minutes, 30 minutes of history each time (no gaps)
        for side, call in ((("a", o.a), ("b", o.b))[turn % 2],):
            try:
                for r in fetch(call.upper(), 1800):
                    st[side][f"{r['mode']}|{r['call']}|{r['hz']}|{r['t']}"] = r
            except Exception as e:  # noqa: BLE001 — a failed query waits for the next cycle
                print(f"{time.strftime('%H:%M:%S')} {call}: {e}", flush=True)
        save(path, st)
        s = tally(st, o.hz, o.sec)
        with open(os.path.join(d, "summary.txt"), "w") as f:
            f.write(time.strftime("%Y-%m-%d %H:%M UTC\n", time.gmtime()) + s)
        print(time.strftime("%H:%M:%S"), s.splitlines()[0], flush=True)
        turn += 1
        time.sleep(every)


if __name__ == "__main__":
    main()
