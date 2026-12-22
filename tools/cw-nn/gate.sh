#!/bin/bash
# gate.sh <weights.vcwn> [more.vcwn …] — ★★ V12 2026-12-02 THE GATE a neural-reader weights file must pass before it is
# switched on anywhere (docs/v12/CW-NN.md): MadPsy's CQ WW 20 m recording through the REAL skimmer (kiq-cw-replay, every
# rule) with the classical reader alone, then with each weights file as the second reader; scored by contest_score.py.
#   PASS = accuracy ≥ 99 % (references + the weekend archive) AND M9PSY's calls found above the classical reader's.
# Env: KIQ (the recording), REF (dir with ref-cl.csv, ref-m9.csv, MASTER.SCP), ARC (the weekend archive), OUT (work dir).
# ★ The Mac stays usable: one replay at a time, nice; ~1–2 min of one core each.
set -euo pipefail
cd "$(dirname "$0")/../.."
KIQ="${KIQ:-$HOME/VibeSDR-test-audio/m9psy-cw/KO_20261129_165318Z_14175000Hz_20m_10b_IQ.kiq}"
REF="${REF:-$HOME/VibeSDR-ml/gate}"
ARC="${ARC:-$HOME/VibeSDR-test-audio/m9psy-cw/reference/cqww-cw-2026}"
OUT="${OUT:-${TMPDIR:-/tmp}/cw-nn-gate}"
mkdir -p "$OUT"
for f in "$KIQ" "$REF/ref-cl.csv" "$REF/ref-m9.csv" "$REF/MASTER.SCP"; do [ -f "$f" ] || { echo "gate: missing $f"; exit 3; }; done
C=android/app/src/main/cpp
nice c++ -std=c++17 -O2 -I $C -I $C/vibedsp vibeserver/kiq-cw-replay.cpp $C/decoders/cw_skimmer.cpp $C/vibedsp/third_party/pffft/pffft.c \
  -lpthread -o "$OUT/replay.new"
[ "$OUT/replay.new" -nt $C/decoders/cw_skimmer.cpp ] || { echo "gate: the replay did not build — not scoring a stale binary"; exit 1; }
mv -f "$OUT/replay.new" "$OUT/replay"
nice "$OUT/replay" "$KIQ" --scp "$REF/MASTER.SCP" > "$OUT/classical.csv" 2> "$OUT/classical.log"
args=(classical "$OUT/classical.csv")
for w in "$@"; do
  n=$(basename "$w" .vcwn)
  VIBE_CW_NN="$w" nice "$OUT/replay" "$KIQ" --scp "$REF/MASTER.SCP" > "$OUT/$n.csv" 2> "$OUT/$n.log"
  grep -q "neural reader ON" "$OUT/$n.log" || { echo "gate: $w did not load:"; grep "neural" "$OUT/$n.log"; exit 1; }
  args+=("$n" "$OUT/$n.csv")
done
python3 tools/cw-nn/contest_score.py --ref-cl "$REF/ref-cl.csv" --ref-m9 "$REF/ref-m9.csv" --archive "$ARC" "${args[@]}" | tee "$OUT/score.txt"
python3 - "$OUT/score.txt" <<'EOF'
import sys
rows = [l.split() for l in open(sys.argv[1]) if l.strip() and not l.startswith('run')]
base = int(rows[0][7]); rc = 0
for r in rows[1:]:
    acc, cov = float(r[6]), int(r[7]); ok = acc >= 99.0 and cov > base
    print(f"{r[0]:16} {'PASS' if ok else 'FAIL'}  accuracy {acc:.1f} % (≥ 99), M9PSY's calls {cov} (classical {base})")
    rc |= 0 if ok else 1
sys.exit(rc)
EOF
