#!/usr/bin/env bash
# test-iq-audio-wefax.sh — b101-iq-decoders2: a REAL chart (Northwood GYA 4610 kHz, 2026-12-02) through the server's own
# per-listener RxPipeline three ways (vibeserver/test-iq-audio.cpp --wefax), compared by tools/wefax-bench/wfcmp.py:
#   ref  fixed 2.7 kHz, AUTO off, NR off — the listener's audio (the clean reference)
#   old  AUTO on — the listener's audio, as a listener-opened WEFAX read it up to b101
#   tap  AUTO on + NR 100 % + a chattering squelch on the audio the host is ALSO fed, and the decoder tap — what it reads now
# PASS: tap's corr ≥ 0.98 and dLine 0 (the header intact). Exit 3 = not run (the recording is not here / no numpy).
# ★ Silent. Needs the test built: VIBE_TESTS=test-iq-audio scripts/run-tests.sh (it is left in $TMPDIR/vibeserver-tests).
set -uo pipefail
cd "$(dirname "$0")/.."
CU8="${WEFAX_CU8:-$HOME/VibeSDR-test-audio/nr-buzzer-wefax-2026-12-02/wefax_4610000_48000.cu8}"
BIN="${TMPDIR:-/tmp}/vibeserver-tests/test-iq-audio"
[ -f "$CU8" ] || { echo "   not run — $CU8 is not here"; exit 3; }
[ -x "$BIN" ] || { echo "   not run — build test-iq-audio first (VIBE_TESTS=test-iq-audio scripts/run-tests.sh)"; exit 3; }
python3 -c 'import numpy' 2>/dev/null || { echo "   not run — wfcmp needs numpy"; exit 3; }
OUT="$(mktemp -d)"
"$BIN" --wefax "$CU8" "$OUT" 100 800 || exit 1
python3 tools/wefax-bench/wfcmp.py "$OUT/ref.pgm" old="$OUT/old.pgm" tap="$OUT/tap.pgm" | tee "$OUT/cmp.txt"
read -r dl corr < <(awk '$1=="tap"{print $2, $4}' "$OUT/cmp.txt")
if [ "$dl" = 0 ] && awk -v c="$corr" 'BEGIN{exit !(c >= 0.98)}'; then
  echo "   ok   tap: corr $corr ≥ 0.98, header intact (dLine 0)"; exit 0
fi
echo "   FAIL tap: corr $corr, dLine $dl (want ≥ 0.98 and 0)"; exit 1
