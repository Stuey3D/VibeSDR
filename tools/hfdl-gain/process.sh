#!/bin/sh
# process.sh <file.cu8>… — hfdl-gain: for each finished recording, dumphfdl (sample-timed) + our decoder in the variants
# that matter + the NN dump. Outputs: $OUT/dh/<name>.json, $OUT/sw/<name>.<variant>.jsonl, $DUMPS/<name>.dump.
set -e
S=/private/tmp/claude-501/s/545421793797/scratchpad
OUT=${OUT:-/Users/stuey3d/vibesdr-ml/hfdl/results}
DUMPS=${DUMPS:-/Users/stuey3d/vibesdr-ml/hfdl/dumps}
BENCH=${BENCH:-$S/b/hfdlbench}
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$OUT/dh" "$OUT/sw" "$OUT/in" "$DUMPS"
for f in "$@"; do
  n=$(basename "$f" .cu8); band=${n%%-*}
  ln -sf "$f" "$OUT/in/$n.cu8"; ln -sf "${f%.cu8}.json" "$OUT/in/$n.json"
  [ -s "$OUT/dh/$n.json" ] || "$here/rundh.sh" "$f" "$OUT/dh/$n.json"
  if [ ! -s "$DUMPS/$n.dump" ]; then
    centre=$(python3 -c "import json;print(json.load(open('${f%.cu8}.json'))['centre'])")
    dials=$(cd "$here" && python3 -c "import sweep;print(' '.join(str(k*1000) for k in sweep.DIALS['$band']))")
    HX_COHDET=1 HX_COHQ=0.45 HX_COHGATE=0.15 HX_DUMP="$DUMPS/$n.dump" nice -n 10 "$BENCH" "$f" 192000 "$centre" $dials > /dev/null
  fi
done
cd "$here"
HX_SYNCLOG=1 python3 sweep.py --iq "$OUT/in" --out "$OUT/sw" --bench "$BENCH" \
  base= m3=HX_MULTI=3 det=HX_COHDET=1,HX_COHQ=0.45,HX_COHGATE=0.15 detm3=HX_COHDET=1,HX_COHQ=0.45,HX_COHGATE=0.15,HX_MULTI=3
