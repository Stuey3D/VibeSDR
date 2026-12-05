#!/usr/bin/env bash
# run.sh — the watch's two Swift copies of the waterfall auto-level against the REAL src/assets/signalProcessor.ts.
#   bash spike/WristSDR/tools/watch-autorange/run.sh        (from anywhere; ~20 s, two small swiftc builds, macOS)
# 1. The two WfAutoLevel blocks (Jr's SignalProcessor.swift, the phone's WatchSpectrumForwarder.swift) must be identical.
# 2. gen_watch_vectors.mjs runs the TS over the watch scenarios (jr and fwd sessions); harness.swift replays each through
#    the Swift and demands every row byte and dbMin/dbMax/wfDbMax bit-exact.
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../../.." && pwd)"
jr="$root/spike/WristSDR/WristSDR/SignalProcessor.swift"
fwd="$root/ios/VibeSDR/WatchSpectrumForwarder.swift"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
block() { sed -n '/^\/\/ ── BEGIN WfAutoLevel ──/,/^\/\/ ── END WfAutoLevel ──/p' "$1"; }
block "$jr" > "$T/a.swift"; block "$fwd" > "$T/b.swift"
if [ ! -s "$T/a.swift" ] || ! cmp -s "$T/a.swift" "$T/b.swift"; then
  echo "FAIL: the WfAutoLevel blocks differ (or are missing):"; diff "$T/a.swift" "$T/b.swift" | head -20; exit 1
fi
echo "WfAutoLevel blocks identical ($(wc -l < "$T/a.swift" | tr -d ' ') lines)"
mkdir -p "$T/jr" "$T/fwd"
cp "$here/harness.swift" "$T/main.swift"   # top-level code must live in main.swift in a multi-file build
nice -n 10 swiftc -O -D JR  "$T/main.swift" "$jr"  -o "$T/hjr"  || exit 1
nice -n 10 swiftc -O -D FWD "$T/main.swift" "$fwd" -o "$T/hfwd" || exit 1
rc=0
for m in jr fwd; do
  node --max-old-space-size=512 --no-warnings "$here/gen_watch_vectors.mjs" "$T/$m" "$m" > "$T/$m.ts.txt" || exit 1
  "$T/h$m" "$T/$m" || rc=1
done
echo "TS reference (jr session):"; cat "$T/jr.ts.txt"
[ $rc -eq 0 ] && echo "PASS" || echo "FAIL"
exit $rc
