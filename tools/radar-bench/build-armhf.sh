#!/usr/bin/env bash
# build-armhf.sh — tools/radar-bench/radar_cpu for a Pi 2 class box (ARMv7 Cortex-A7, NEON), statically linked, in the
# existing cross image (vibeserver-cross:bookworm-armhf — a cross-compile on the host's own architecture, never qemu).
# Out: /tmp/radar_cpu_armhf. Copy it to the Pi's /tmp, run it (silent, ~1 min, one core), delete it.
set -euo pipefail
cd "$(dirname "$0")/../.."
docker run --rm -v "$PWD":/src -v /tmp:/out -w /src vibeserver-cross:bookworm-armhf bash -c '
  set -e; CC=arm-linux-gnueabihf-gcc; CXX=arm-linux-gnueabihf-g++; F="-O2 -marm -mcpu=cortex-a7 -mfpu=neon-vfpv4 -mfloat-abi=hard"
  V=android/app/src/main/cpp/vibedsp
  $CC $F -c $V/third_party/pffft/pffft.c -o /tmp/pffft.o
  $CC $F -I $V/third_party/kissfft -c $V/third_party/kissfft/kiss_fft.c -o /tmp/kiss_fft.o
  $CC $F -I $V/third_party/kissfft -c $V/third_party/kissfft/kiss_fftr.c -o /tmp/kiss_fftr.o
  $CXX -std=c++17 $F -static -I android/app/src/main/cpp -I $V tools/radar-bench/radar_cpu.cpp $V/fft.cpp /tmp/pffft.o /tmp/kiss_fft.o /tmp/kiss_fftr.o -o /out/radar_cpu_armhf
  file /out/radar_cpu_armhf 2>/dev/null || ls -la /out/radar_cpu_armhf'
