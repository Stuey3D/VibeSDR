#!/usr/bin/env bash
# ★★★ VoiceNR / AudioImpulseBlanker (vibedsp/voice_clean): the SIMD build and the SCALAR build compute the same audio.
#
# vibeserver/test-voice-clean.cpp is built twice — as it ships (NEON on ARM, SSE2 on x86) and with VIBE_FORCE_SCALAR +
# PFFFT_SIMD_DISABLE (the path an ARMv6 / plain-i686 build takes) — each run with --dump, and the two dumps compared:
# every NR output within float rounding (≤ −100 dB of the signal, no sample off by more than 1e-4), every NB output
# within the same bar. The blanker's yes/no decisions are made on sums both builds add in the same order (voice_clean's
# vdot), so its repairs are meant to land identically; a flipped decision would show here as a large difference.
set -euo pipefail
cd "$(dirname "$0")/.."
V=android/app/src/main/cpp/vibedsp
OUT="${TMPDIR:-/tmp}/vibe-voice-clean-simd.$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT
CXX="${CXX:-g++}"; CC="${CC:-cc}"
echo "── voice_clean: SIMD vs scalar ($(uname -m)) ──"
"$CC" -O3 -c -o "$OUT/pffft_simd.o"   "$V/third_party/pffft/pffft.c"
"$CC" -O3 -c -DPFFFT_SIMD_DISABLE -o "$OUT/pffft_scalar.o" "$V/third_party/pffft/pffft.c"
"$CXX" -std=c++17 -O3 -ffp-contract=fast -I vibeserver -I "$V" -I android/app/src/main/cpp -o "$OUT/simd"   vibeserver/test-voice-clean.cpp "$V/voice_clean.cpp" "$OUT/pffft_simd.o"
"$CXX" -std=c++17 -O3 -ffp-contract=fast -DVIBE_FORCE_SCALAR -I vibeserver -I "$V" -I android/app/src/main/cpp -o "$OUT/scalar" vibeserver/test-voice-clean.cpp "$V/voice_clean.cpp" "$OUT/pffft_scalar.o"
"$OUT/simd"   --dump "$OUT/simd.f32"   > "$OUT/simd.log"   || { cat "$OUT/simd.log";   echo "   FAIL the SIMD build's own checks"; exit 1; }
"$OUT/scalar" --dump "$OUT/scalar.f32" > "$OUT/scalar.log" || { cat "$OUT/scalar.log"; echo "   FAIL the scalar build's own checks"; exit 1; }
tail -1 "$OUT/simd.log" | sed 's/^/   SIMD:   /'; tail -1 "$OUT/scalar.log" | sed 's/^/   scalar: /'
python3 - "$OUT/simd.f32" "$OUT/scalar.f32" <<'EOF'
import sys, array, math
a = array.array('f'); b = array.array('f')
a.frombytes(open(sys.argv[1], 'rb').read()); b.frombytes(open(sys.argv[2], 'rb').read())
if len(a) != len(b): print(f"   FAIL dump sizes differ: {len(a)} vs {len(b)}"); sys.exit(1)
se = sum((x - y) ** 2 for x, y in zip(a, b)); ss = sum(y * y for y in b) or 1e-30
mx = max(abs(x - y) for x, y in zip(a, b))
rel = 10 * math.log10(se / ss + 1e-40)
print(f"   {len(a)} samples compared: max |diff| {mx:.2e}, diff/signal {rel:.1f} dB")
if mx > 1e-4 or rel > -100: print("   FAIL SIMD and scalar disagree beyond float rounding"); sys.exit(1)
print("   PASS")
EOF
