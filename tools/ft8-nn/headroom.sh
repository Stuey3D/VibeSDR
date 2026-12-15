#!/bin/bash
# headroom.sh HOUR.f32 START_UTC OUTDIR — ★ V12 12-10 (ft8-nn) the same audio through our decoder (live / no AP / max) and
# WSJT-X jt9 -d 3 (Debian's packaged 2.6.1 as a black box in Docker, no mycall, AP-tagged lines dropped = AP off).
# Then headroom.py compares them slot by slot. Needs ft8nn (FT8NN=…), docker (image ftxref-jt9: tools/ft8-bench/ref).
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
F=$1; T0=$2; O=$3; mkdir -p "$O"
B=$(basename "$F" .f32)
FT8NN="${FT8NN:?FT8NN = the ft8nn binary}"
PY="${PY:-python3}"
"$PY" - "$F" "$O/$B.wav" <<'EOF'
import sys, numpy as np, wave
a = np.fromfile(sys.argv[1], np.float32); nz = a[a != 0]
pk = np.percentile(np.abs(nz), 99.995) if len(nz) else 1.0
w = wave.open(sys.argv[2], 'wb'); w.setnchannels(1); w.setsampwidth(2); w.setframerate(12000)
w.writeframes(np.clip(a / pk * 20000, -32767, 32767).astype('<i2').tobytes()); w.close()
EOF
for p in live noap max; do
  [ -s "$O/$B.$p.txt" ] || nice -n 10 "$FT8NN" decode "$O/$B.wav" "$T0" --profile $p > "$O/$B.$p.txt" 2> "$O/$B.$p.err"
done
if [ ! -s "$O/$B.jt9raw" ]; then
  R="$HOME/Library/Caches/ftxref/$B"; mkdir -p "$R"
  python3 "$here/../ft8-bench/ref/cutslots.py" "$O/$B.wav" "$T0" 15 "$R" >/dev/null
  # ★ silent slots (the tap's gaps) out: jt9 would spend its seconds on nothing
  "$PY" - "$R" <<'EOF'
import sys, os, glob, wave, numpy as np
for f in glob.glob(sys.argv[1] + '/*.wav'):
    w = wave.open(f); x = np.frombuffer(w.readframes(w.getnframes()), np.int16)
    if not np.any(x[:12000 * 14]): os.remove(f)
EOF
  n=$(ls "$R" | wc -l | tr -d ' ')
  docker run --rm --cpus 1 -v "$R:/w" -w /w ftxref-jt9 nice -n 10 bash -c \
    "/usr/bin/time -f 'jt9 -d 3: CPU user %U s for $n slots' jt9 -8 -p 15 -d 3 *.wav" > "$O/$B.jt9raw" 2> "$O/$B.jt9.err"
  rm -rf "$R"
fi
"$PY" "$here/headroom.py" "$O/$B" "$T0"
