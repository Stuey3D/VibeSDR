#!/bin/bash
# gate_full.sh <weights.vcwn> [more.vcwn …] — ★★ V12 2026-12-03 (v9) the FULL gate for a new neural-reader weights file,
# beside the classical reader alone and the current file (v8c), through the REAL skimmer (kiq-cw-replay, every rule):
#   (a) MadPsy's CQ WW 20 m recording (42 min)      → contest_score.py (refs + weekend archive) + snr_funnel.py (by his SNR)
#   (b) the HELD-OUT 20 m weekday capture (M9PSY iq96 12-02 13:19, 170 min, never trained on) → heldout_score.py (by his SNR)
# Each with the net's confident copies ON (VIBE_CW_NNCONF default 0.9) and OFF (0) — the live box may run either.
# PASS (docs/v12/CW-NN.md): accuracy ≥ 99 % on BOTH, no SNR bucket below ~98 %, M9PSY coverage ≥ v8c's.
# Env: KIQ, REF (ref-cl.csv, ref-m9.csv, MASTER.SCP), ARC (weekend archive), HO (held-out cf32), HO_START (its unix start),
#      BASE (the current file, default ~/VibeSDR-ml/vcwn/cw-v8c.vcwn), OUT (work dir), CONF ("0.9 0" by default).
# ★ The Mac stays usable: one replay at a time, nice 10; ~2 min of one core per contest run, ~3 min per held-out run.
set -euo pipefail
cd "$(dirname "$0")/../.."
KIQ="${KIQ:-$HOME/VibeSDR-test-audio/m9psy-cw/KO_20261129_165318Z_14175000Hz_20m_10b_IQ.kiq}"
REF="${REF:-$HOME/VibeSDR-ml/gate}"
ARC="${ARC:-$HOME/VibeSDR-test-audio/m9psy-cw/reference/cqww-cw-2026}"
HO="${HO:?HO = the held-out capture as cf32 (node zf2cf32.mjs m9_14045000_20261202T1319.zf ho.cf32 37 1)}"
HO_START="${HO_START:-1796217571.132}"
BASE="${BASE:-$HOME/VibeSDR-ml/vcwn/cw-v8c.vcwn}"
OUT="${OUT:-${TMPDIR:-/tmp}/cw-nn-gate-full}"
CONF="${CONF:-0.9 0}"
# ★ the comparer's spots.json is a ROLLING ~48 h window: judged against it, the held-out day's verdicts drift (SM5D became a
# "bust" on 12-03 16:09 once 12-01 rolled out). Score against a frozen copy (the 12-01 11:09 … 12-03 16:09 union).
export SPOTS="${SPOTS:-$HOME/VibeSDR-ml/gate/heldout-spots.json}"
mkdir -p "$OUT"
for f in "$KIQ" "$HO" "$REF/ref-cl.csv" "$REF/ref-m9.csv" "$REF/MASTER.SCP" "$BASE" "$SPOTS"; do [ -f "$f" ] || { echo "gate: missing $f"; exit 3; }; done
C=android/app/src/main/cpp
nice c++ -std=c++17 -O2 -I $C -I $C/vibedsp vibeserver/kiq-cw-replay.cpp $C/decoders/cw_skimmer.cpp $C/vibedsp/third_party/pffft/pffft.c \
  -lpthread -o "$OUT/replay.new" 2> "$OUT/build.log"
[ "$OUT/replay.new" -nt $C/decoders/cw_skimmer.cpp ] || { echo "gate: the replay did not build — not scoring a stale binary"; exit 1; }
mv -f "$OUT/replay.new" "$OUT/replay"
LOGS=(VIBE_CW_IDLOG=1 VIBE_CW_WORDLOG=1 VIBE_CW_SIGLOG=1)
contest() { env "${LOGS[@]}" "$@" nice -n 10 "$OUT/replay" "$KIQ" --scp "$REF/MASTER.SCP"; }
heldout() { env VIBE_CW_IDLOG=1 "$@" nice -n 10 "$OUT/replay" x --cf32 "$HO" --rate 96000 --start "$HO_START" --lo 13997000 --hi 14093000 --scp "$REF/MASTER.SCP"; }
[ -s "$OUT/c-classical.csv" ] || contest > "$OUT/c-classical.csv" 2> "$OUT/c-classical.log"
[ -s "$OUT/h-classical.csv" ] || heldout > "$OUT/h-classical.csv" 2> "$OUT/h-classical.log"
crun=(classical "$OUT/c-classical.csv"); funnel=("$OUT/c-classical"); hruns=("$OUT/h-classical")
for k in $CONF; do
  for w in "$BASE" "$@"; do
    n=$(basename "$w" .vcwn)-c$k
    [ -s "$OUT/c-$n.csv" ] || contest VIBE_CW_NN="$w" VIBE_CW_NNCONF=$k > "$OUT/c-$n.csv" 2> "$OUT/c-$n.log"
    grep -q "neural reader ON" "$OUT/c-$n.log" || { echo "gate: $w did not load:"; grep "neural" "$OUT/c-$n.log"; exit 1; }
    [ -s "$OUT/h-$n.csv" ] || heldout VIBE_CW_NN="$w" VIBE_CW_NNCONF=$k > "$OUT/h-$n.csv" 2> "$OUT/h-$n.log"
    crun+=("$n" "$OUT/c-$n.csv"); funnel+=("$OUT/c-$n"); hruns+=("$OUT/h-$n")
  done
done
{
  echo "== (a) CQ WW 20 m (42 min, M9PSY's 412)"
  python3 tools/cw-nn/contest_score.py --ref-cl "$REF/ref-cl.csv" --ref-m9 "$REF/ref-m9.csv" --archive "$ARC" "${crun[@]}"
  echo; echo "== (a) by M9PSY's SNR"
  GATE="$REF" ARC="$ARC" python3 tools/cw-nn/snr_funnel.py "${funnel[@]}"
  echo; echo "== (b) held-out 20 m weekday (12-02 13:19)"
  python3 tools/cw-nn/heldout_score.py --start "$HO_START" "${hruns[@]}"
} > "$OUT/score.txt" 2>&1
cat "$OUT/score.txt"
