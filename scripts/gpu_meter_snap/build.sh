#!/bin/bash
# Build + run the native GPU meters' snapshot harness (main.mm): PNGs of every meter and readout face, drawn by the app's
# own core (modules/vibe-spectrum/VibeGpuMeterCore.mm). macOS only. Usage: scripts/gpu_meter_snap/build.sh [out-dir]
set -euo pipefail
cd "$(dirname "$0")/../.."
OUT="${1:-${TMPDIR:-/tmp}/gpu_meters}"
mkdir -p "$OUT"
# the faceplate's real tokens (chassis × display), straight from src/constants/faceplate.ts
node --no-warnings scripts/gpu_meter_snap/tokens.mjs > "$OUT/tokens.json"
nice -n 10 xcrun --sdk macosx clang++ -std=c++20 -O1 -fobjc-arc \
  -I modules/vibe-spectrum -I android/app/src/main/cpp/spectrum \
  scripts/gpu_meter_snap/main.mm modules/vibe-spectrum/VibeGpuMeterCore.mm \
  -framework Foundation -framework Metal -framework CoreText -framework CoreGraphics -framework ImageIO \
  -framework UniformTypeIdentifiers -o "$OUT/gpu_meter_snap"
"$OUT/gpu_meter_snap" "$OUT" "$PWD"
