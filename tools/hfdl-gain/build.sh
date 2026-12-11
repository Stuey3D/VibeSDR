#!/bin/sh
# Build hfdlbench (tools/hfdl-gain) into $1 (default: the scratch dir). Run from the repo root.
set -e
OUT=${1:-/private/tmp/claude-501/s/545421793797/scratchpad/b}
mkdir -p "$OUT"
VDSP=android/app/src/main/cpp/vibedsp; KISS=$VDSP/third_party/kissfft
for f in $VDSP/third_party/pffft/pffft.c $KISS/kiss_fft.c $KISS/kiss_fftr.c; do
  o="$OUT/$(basename "$f" .c).o"; [ "$o" -nt "$f" ] || cc -O2 -c -I$KISS -o "$o" "$f"
done
c++ -std=c++17 -O2 -Wno-unused-result -I android/app/src/main/cpp -I $VDSP -I $KISS -I tools/hfdl-gain -o "$OUT/hfdlbench" tools/hfdl-gain/hfdlbench.cpp \
  $VDSP/channelizer.cpp $VDSP/fft.cpp $VDSP/ddc.cpp "$OUT/pffft.o" "$OUT/kiss_fft.o" "$OUT/kiss_fftr.o" -lpthread
