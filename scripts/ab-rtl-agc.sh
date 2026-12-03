#!/usr/bin/env bash
# ab-rtl-agc.sh — ★★ b101 A/B the EXPERIMENTAL burst AGC (and DAB's tight IF filter) on ONE RTL of ONE VibeServer.
#
# The server logs one "[AGC-AB] key=value …" line a minute per mode in BOTH settings (vibe_agc_experimental_impl.inc), and one
# "[AGC-AB] mode=dab-lock …" line per multiplex entry. This script flips the owner's switch every N minutes by editing that
# radio's entry in the server's config.json (the config watch applies it LIVE — no restart, listeners stay), then pulls the
# log for the run and tabulates the lines by setting.
#
#   run        scripts/ab-rtl-agc.sh run <ssh-host> <radio-serial> [--what burst|listen|dabTightIf] [--minutes 10] [--cycles 6]
#              [--config /etc/vibeserver/config.json] [--unit 'vibeserver*'] [--out ab-<serial>-<what>-<time>.log]
#              Alternates OFF / ON (OFF first), `cycles` times each, then puts the switch back the way it found it.
#              --what burst      agcStyle peak ↔ burst          (ADS-B, AIS, VDL2 — put the radio in the mode first)
#              --what listen     agcStyle burst + agcBurstListen off ↔ on   (airband / FM listening, VibeAGC on)
#              --what dabTightIf dabTightIf off ↔ on             (DAB — the multiplex to judge, e.g. 10D, already playing)
#   summarise  scripts/ab-rtl-agc.sh summarise <log-file>
#              A table per mode (and per multiplex for DAB) for each setting: minutes, mean msgs/min, aircraft, max range,
#              MMSIs, clip share, gain; DAB MER, FIC OK, audio units lost, time to lock (FIC / audio).
#
# ★★★ NOT ON A SERVER SOMEBODY IS LISTENING TO without asking — the switch changes the gain for everybody on that radio, and
#     DAB's filter for everybody in DAB. Needs: ssh to the box, sudo for the config file, python3 on both ends (no packages).
# ★ A minute line straddling a flip is dropped (the first minute after each flip is a settling minute: the script marks the
#   flips in the log and the summary skips lines within 70 s after one).
set -euo pipefail

cmd="${1:-}"; shift || true

summarise() {
  python3 - "$1" <<'PY'
import re, sys, statistics as st
from collections import defaultdict
rows = []   # (t, setting, kv)
flip_t = []
setting = None
for line in open(sys.argv[1], errors='replace'):
    m = re.search(r'AB-FLIP (\S+)=(\S+) at (\d+)', line)
    if m:
        setting = f"{m.group(1)}={m.group(2)}"; flip_t.append(int(m.group(3))); continue
    if '[AGC-AB]' not in line: continue
    ts = re.match(r'^(\d+(?:\.\d+)?)\s', line)
    t = float(ts.group(1)) if ts else None
    kv = dict(re.findall(r'(\w+)=(\S+)', line.split('[AGC-AB]', 1)[1]))
    rows.append((t, setting, kv))
def settled(t):
    return t is None or not any(0 <= t - f < 70 for f in flip_t)
def num(v):
    try: return float(v)
    except: return None
groups = defaultdict(list)
for t, s, kv in rows:
    mode = kv.get('mode', '?')
    if mode != 'dab-lock' and not settled(t): continue
    who = s or f"style={kv.get('style','?')}" + (f" tightif={kv['tightif']}" if 'tightif' in kv else '')
    key = (mode, kv.get('block', kv.get('band', '')), who)
    groups[key].append(kv)
cols = {'adsb': ['msgs', 'aircraft', 'maxkm', 'clip', 'gain'], 'ais': ['msgs', 'mmsi', 'clip', 'gain'], 'vdl2': ['msgs', 'clip', 'gain'],
        'listen': ['rail', 'gain'], 'dab': ['mer', 'fibok', 'aubad', 'audue', 'gain', 'if'], 'dab-lock': ['lockfic', 'lockaudio', 'gain', 'if']}
last = None
for (mode, sub, who), kvs in sorted(groups.items()):
    c = cols.get(mode, [])
    if mode != last:
        print(f"\n{mode}" + ("  (one row per multiplex entry: seconds to FIC sync / first audio; -1 = never)" if mode == 'dab-lock' else "  (per minute)"))
        print(f"  {'':10} {'setting':28} {'n':>4} " + ' '.join(f"{x:>10}" for x in c))
        last = mode
    vals = []
    for x in c:
        xs = [num(k.get(x)) for k in kvs]; xs = [v for v in xs if v is not None and v >= 0]
        vals.append(f"{st.mean(xs):10.3f}" if xs and max(xs) < 10 else (f"{st.mean(xs):10.1f}" if xs else f"{'-':>10}"))
    print(f"  {sub:10} {who:28} {len(kvs):4} " + ' '.join(vals))
if not rows: print("no [AGC-AB] lines in this log")
PY
}

if [ "$cmd" = summarise ]; then
  [ -f "${1:-}" ] || { echo "usage: $0 summarise <log-file>" >&2; exit 2; }
  summarise "$1"; exit 0
fi
if [ "$cmd" != run ]; then sed -n '2,24p' "$0"; exit 2; fi

host="${1:?ssh host}"; serial="${2:?radio serial}"; shift 2
what=burst; minutes=10; cycles=6; config=/etc/vibeserver/config.json; unit='vibeserver*'; out=""
while [ $# -gt 0 ]; do
  case "$1" in
    --what) what="$2"; shift 2 ;; --minutes) minutes="$2"; shift 2 ;; --cycles) cycles="$2"; shift 2 ;;
    --config) config="$2"; shift 2 ;; --unit) unit="$2"; shift 2 ;; --out) out="$2"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
case "$what" in burst|listen|dabTightIf) ;; *) echo "--what burst|listen|dabTightIf" >&2; exit 2 ;; esac
out="${out:-ab-${serial}-${what}-$(date +%Y%m%d-%H%M).log}"

# setkeys <0|1|restore> [json] — the radio's keys in config.json, written as the setup page would (atomically, same owner and
# mode). Prints what they were before. "restore" puts back the JSON it is given.
setkeys() {
  ssh "$host" "sudo python3 - '$config' '$serial' '$what' '$1' '${2:-}'" <<'PY'
import json, os, sys, tempfile
path, serial, what, on, orig = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], sys.argv[5]
cfg = json.load(open(path))
hit = [r for r in cfg.get('radios', []) if str(r.get('serial')) == serial]
if not hit: sys.exit(f"no radio with serial {serial} in {path}")
r = hit[0]
before = {k: r.get(k) for k in ('agcStyle', 'agcBurstListen', 'dabTightIf')}
if on == 'restore':
    for k, v in json.loads(orig).items():
        if v is None: r.pop(k, None)
        else: r[k] = v
elif what == 'burst': r['agcStyle'] = 'burst' if on == '1' else 'peak'
elif what == 'listen': r['agcStyle'] = 'burst'; r['agcBurstListen'] = on == '1'
else: r['dabTightIf'] = on == '1'
st = os.stat(path)
fd, tmp = tempfile.mkstemp(dir=os.path.dirname(path))
with os.fdopen(fd, 'w') as f: json.dump(cfg, f, indent=2); f.write('\n')
os.chown(tmp, st.st_uid, st.st_gid); os.chmod(tmp, st.st_mode & 0o777); os.replace(tmp, path)
print(json.dumps(before))
PY
}

echo "A/B ${what} on ${host} radio ${serial}: ${cycles} × (off ${minutes} min, on ${minutes} min) → ${out}"
orig="$(setkeys 0)"; echo "found: ${orig}"
restore() { echo "putting it back: ${orig}"; setkeys restore "${orig}" >/dev/null || echo "!! could not restore — check ${config} on ${host}"; }
trap restore EXIT
start="$(ssh "$host" date +%s)"
flips="$(mktemp)"
for ((i = 1; i <= cycles; i++)); do
  for on in 0 1; do
    setkeys "$on" >/dev/null
    t="$(ssh "$host" date +%s)"
    echo "AB-FLIP ${what}=${on} at ${t}" | tee -a "$flips"
    sleep $((minutes * 60))
  done
done
# the run's [AGC-AB] lines (epoch first: journalctl -o short-unix) with the flips interleaved by time
lines="$(mktemp)"
ssh "$host" "journalctl -u '$unit' --since @${start} -o short-unix --no-pager | grep -F '[AGC-AB]'" > "$lines" || true
{ awk '{ print $NF "\t" $0 }' "$flips"; awk '{ print $1 "\t" $0 }' "$lines"; } | sort -n -k1,1 | cut -f2- > "$out"
rm -f "$flips" "$lines"
echo; summarise "$out"
