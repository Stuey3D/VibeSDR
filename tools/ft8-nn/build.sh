#!/usr/bin/env bash
# Build tools/ft8-nn/ft8nn (V12 12-10 ft8-nn) and the bench's ft8_wav from the server's own decoder sources, -O2.
#   OUT=dir bash tools/ft8-nn/build.sh            (Mac or Linux; the Ryzen has no compiler — build on the Lenovo, copy over)
set -euo pipefail
cd "$(dirname "$0")/../.."
CPP=android/app/src/main/cpp
OUT="${OUT:-${TMPDIR:-/tmp}/ft8-nn}"
mkdir -p "$OUT/obj"
for f in $CPP/ft8_lib/ft8/*.c $CPP/ft8_lib/fft/kiss_fft.c $CPP/ft8_lib/fft/kiss_fftr.c $CPP/ft8_lib/common/monitor.c $CPP/vibedsp/third_party/pffft/pffft.c; do
  cc -O2 -c -I "$CPP/ft8_lib" -o "$OUT/obj/$(basename "$f" .c).o" "$f"
done
SRC="$CPP/decoders/ft8_decoder.cpp $CPP/decoders/ftx_fine.cpp"
c++ -std=c++17 -O2 -DVIBE_FT8_NET=1 $( [ "$(uname)" = Darwin ] && echo -framework Accelerate) -I "$CPP" -I "$CPP/ft8_lib" -o "$OUT/ft8nn" tools/ft8-nn/ft8nn.cpp $SRC "$OUT"/obj/*.o -lpthread
c++ -std=c++17 -O2 -DVIBE_FT8_NET=1 $( [ "$(uname)" = Darwin ] && echo -framework Accelerate) -I "$CPP" -I "$CPP/ft8_lib" -o "$OUT/ft8_wav" tools/ft8-bench/ft8_wav.cpp $SRC "$OUT"/obj/*.o -lpthread
echo "$OUT/ft8nn $OUT/ft8_wav"
