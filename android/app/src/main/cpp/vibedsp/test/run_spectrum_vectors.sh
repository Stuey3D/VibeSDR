#!/usr/bin/env bash
# run_spectrum_vectors.sh — the Android native SpectrumProcessor against the REAL src/assets/signalProcessor.ts.
#   bash android/app/src/main/cpp/vibedsp/test/run_spectrum_vectors.sh      (from anywhere; ~5 s, one small compile)
# 1. gen_spectrum_vectors.mjs runs today's TS over the scripted session (VHF original + the HF few-giants scenarios).
# 2. The same session through the PRE-RULE TS (51240bd4e^, from git) is the baseline: every frame of every scenario where
#    the few-giants rule does not engage must be byte-identical to it (Stuart: the waterfall auto level is precious).
#    No git history (a tarball) → the baseline half says NOT RUN and the TS↔C++ half still runs.
# 3. test_spectrum_processor.cpp replays both: rows, dB window and wfDbMax EXACT, per-scenario engaged counts.
set -uo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../../../../../../.." && pwd)"
T="$(mktemp -d)"; trap 'rm -rf "$T"' EXIT
mkdir -p "$T/cur" "$T/pre/assets" "$T/pre/utils"
c++ -std=c++17 -O2 -Wall -I "$here/.." "$here/test_spectrum_processor.cpp" "$here/../spectrum_processor.cpp" -o "$T/t" || exit 1
node --max-old-space-size=512 --no-warnings "$here/gen_spectrum_vectors.mjs" "$T/cur" >/dev/null || exit 1
base=""
if git -C "$root" show 51240bd4e^:src/assets/signalProcessor.ts > "$T/pre/assets/signalProcessor.ts" 2>/dev/null; then
  cp "$root/src/utils/wfBright.ts" "$T/pre/utils/"
  SP_TS="$T/pre/assets/signalProcessor.ts" node --max-old-space-size=512 --no-warnings "$here/gen_spectrum_vectors.mjs" "$T/pre" >/dev/null || exit 1
  base="$T/pre"
else
  echo "pre-rule baseline NOT RUN (no git history for 51240bd4e^)"
fi
"$T/t" "$T/cur" $base
