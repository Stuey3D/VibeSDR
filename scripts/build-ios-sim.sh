#!/usr/bin/env bash
# VibeSDR — build the app for the Apple-Silicon iPad SIMULATOR (12-17, the native GPU renderer's dev loop:
# docs/v12/NATIVE-GPU-RENDERER.md). Local signed builds do not launch on the Mac, the simulator does.
#
# Two prebuilt libs are device-only (platform 2), so this links simulator copies (platform 7) for the build and ALWAYS
# puts the device ones back (trap) — what real builds link is never changed:
#   modules/vibe-local-sdr/libs/sim/libvibelocalsdr_ios.a   (SIM=1 modules/vibe-local-sdr/build_ios.sh)
#   ios/VibeSDR/opus/sim/libopus.a                          (Opus 1.5.2, cmake -DCMAKE_SYSTEM_NAME=iOS, iphonesimulator)
# Both sim folders are git-ignored. Usage: scripts/build-ios-sim.sh [simulator name]   (default iPad Pro 13-inch (M5))
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SIM_NAME="${1:-iPad Pro 13-inch (M5)}"
LSDR="$ROOT/modules/vibe-local-sdr/libs"
OPUS="$ROOT/ios/VibeSDR/opus"
for f in "$LSDR/sim/libvibelocalsdr_ios.a" "$OPUS/sim/libopus.a"; do
  [ -f "$f" ] || { echo "missing $f — see the header of this script"; exit 1; }
done
BK="$(mktemp -d)"
cp "$LSDR/libvibelocalsdr_ios.a" "$BK/lsdr.a"; cp "$OPUS/libopus.a" "$BK/opus.a"
restore() { cp "$BK/lsdr.a" "$LSDR/libvibelocalsdr_ios.a"; cp "$BK/opus.a" "$OPUS/libopus.a"; rm -rf "$BK"; echo "device libs restored"; }
trap restore EXIT
cp "$LSDR/sim/libvibelocalsdr_ios.a" "$LSDR/libvibelocalsdr_ios.a"
cp "$OPUS/sim/libopus.a" "$OPUS/libopus.a"
cd "$ROOT/ios"
xcodebuild -workspace VibeSDR.xcworkspace -scheme VibeSDR -configuration Release \
  -destination "platform=iOS Simulator,name=$SIM_NAME" -derivedDataPath "$ROOT/ios/build/sim" \
  ONLY_ACTIVE_ARCH=YES ARCHS=arm64 build
echo "app: $ROOT/ios/build/sim/Build/Products/Release-iphonesimulator/VibeSDR.app"
