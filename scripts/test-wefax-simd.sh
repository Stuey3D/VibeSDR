#!/usr/bin/env bash
# ★★ The WEFAX receiver (decoders/radiofax.cpp, b101 clean-room): the SIMD build and the SCALAR build draw the same chart.
#
# vibeserver/test-wefax-demod.cpp is built twice — as it ships (NEON on ARM, SSE2 on x86) and with VIBE_FORCE_SCALAR (the
# path an ARMv6 / plain-i686 build takes) — each runs its own checks, then decodes the same transmission (start tone,
# phasing, a chart at 8 dB SNR, stop tone) with --dump. The events must match exactly; the pixels may differ only where
# float rounding tips a grey across a step of 1/255: no pixel off by more than 2, and fewer than 0.5 % off at all.
set -euo pipefail
cd "$(dirname "$0")/.."
OUT="${TMPDIR:-/tmp}/vibe-wefax-simd.$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
CXX="${CXX:-g++}"
echo "── WEFAX receiver: SIMD vs scalar ($(uname -m)) ──"
SRCS="vibeserver/test-wefax-demod.cpp android/app/src/main/cpp/decoders/radiofax.cpp"
"$CXX" -std=c++17 -O2 -I vibeserver -I android/app/src/main/cpp -o "$OUT/simd" $SRCS
"$CXX" -std=c++17 -O2 -DVIBE_FORCE_SCALAR -I vibeserver -I android/app/src/main/cpp -o "$OUT/scalar" $SRCS
"$OUT/simd"   > "$OUT/simd.log"   || { cat "$OUT/simd.log";   echo "   FAIL the SIMD build's own checks"; exit 1; }
"$OUT/scalar" > "$OUT/scalar.log" || { cat "$OUT/scalar.log"; echo "   FAIL the scalar build's own checks"; exit 1; }
head -1 "$OUT/simd.log" | sed 's/^/   /'; tail -1 "$OUT/simd.log" | sed 's/^/   SIMD:   /'
head -1 "$OUT/scalar.log" | sed 's/^/   /'; tail -1 "$OUT/scalar.log" | sed 's/^/   scalar: /'
"$OUT/simd" --dump "$OUT/simd.bin" >/dev/null
"$OUT/scalar" --dump "$OUT/scalar.bin" >/dev/null
python3 - "$OUT/simd.bin" "$OUT/scalar.bin" <<'PY'
import sys
def load(p):
    d = open(p, 'rb').read()
    i = d.index(b'\n'); j = d.index(b'\n', i + 1)
    return d[:j].decode('utf-8', 'replace'), d[j + 1:]
ha, a = load(sys.argv[1]); hb, b = load(sys.argv[2])
if ha != hb: print("   FAIL the events differ:\n     SIMD:   " + ha.replace('\n', ' / ') + "\n     scalar: " + hb.replace('\n', ' / ')); sys.exit(1)
if len(a) != len(b): print(f"   FAIL picture sizes differ: {len(a)} vs {len(b)}"); sys.exit(1)
diff = [abs(x - y) for x, y in zip(a, b)]
mx = max(diff) if diff else 0; n = sum(1 for v in diff if v)
print(f"   events identical ({ha.splitlines()[0]}); {len(a)} pixels compared: max |diff| {mx}, {n} differ ({100.0 * n / max(1, len(a)):.3f} %)")
if mx > 2 or n > 0.005 * len(a): print("   FAIL SIMD and scalar disagree beyond float rounding"); sys.exit(1)
print("   PASS")
PY
