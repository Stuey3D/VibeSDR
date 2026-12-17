#!/usr/bin/env bash
# VibeSDR V5 — build the GPL-FREE iOS static lib (libvibelocalsdr_ios.a).
#
# Compiles the clean-room engine (vibedsp + net_shim + the native-only shim +
# decoders + ft8_lib) for iOS arm64 into a single static lib. NO SDR++ / FFTW /
# VOLK / zstd — that is the whole point of V5 (App-Store-clean, RTL-TCP retained).
#
# iOS has no USB host SDR, so the shim's librtlsdr path uses the no-op
# rtl_sdr_stub.h (see ../../android/app/src/main/cpp). Compiling a plain C++ static
# lib with the Xcode 27 beta clang is fine — the beta's RN/Hermes runtime issue is
# about launching the app, not building our own code.
#
# Usage:  ./build_ios.sh           (device arm64; output -> libs/libvibelocalsdr_ios.a)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
CPP="$HERE/../../android/app/src/main/cpp"          # shared native sources
# ★ SIM=1 (12-17, the native GPU renderer's dev loop): an Apple-Silicon SIMULATOR copy in libs/sim/ for local simulator
#   builds only (scripts/build-ios-sim.sh). The device lib above is untouched and is still what every real build links.
PLAT=iphoneos; [ "${SIM:-0}" = 1 ] && PLAT=iphonesimulator
OUT="$HERE/libs/libvibelocalsdr_ios.a"; [ "$PLAT" = iphonesimulator ] && OUT="$HERE/libs/sim/libvibelocalsdr_ios.a" && mkdir -p "$HERE/libs/sim"
WORK="$(mktemp -d)"
MIN_IOS=16.4

# Toolchain: prefer an Xcode with the iphoneos SDK (CLT alone has only macosx).
if ! xcrun --sdk iphoneos --show-sdk-path >/dev/null 2>&1; then
  for X in /Applications/Xcode.app /Applications/Xcode-beta.app; do
    [ -d "$X" ] && export DEVELOPER_DIR="$X/Contents/Developer" && break
  done
fi
SDK="$(xcrun --sdk $PLAT --show-sdk-path)"
CLANG="$(xcrun --sdk $PLAT --find clang)"
CLANGXX="$(xcrun --sdk $PLAT --find clang++)"
LIBTOOL="$(xcrun --sdk $PLAT --find libtool)"
echo "$PLAT SDK: $SDK"

ARCH="-arch arm64 -isysroot $SDK -mios-version-min=$MIN_IOS"
[ "$PLAT" = iphonesimulator ] && ARCH="-target arm64-apple-ios$MIN_IOS-simulator -isysroot $SDK"
INC="-I$CPP -I$CPP/vibedsp -I$CPP/ft8_lib -I$CPP/spyserver"
CXXFLAGS="-std=c++17 -O3 -ffp-contract=fast -fvisibility=hidden -DVIBE_DAB_PFFFT=1"   # ★ DAB OFDM via PFFFT (pffft.c is compiled below)
CFLAGS="-O3 -ffp-contract=fast"
# vibedsp's vendored KissFFT is prefixed vibe_* to avoid clashing with ft8_lib's.
KISSPFX="-Dkiss_fft_alloc=vibe_kiss_fft_alloc -Dkiss_fft=vibe_kiss_fft \
  -Dkiss_fft_stride=vibe_kiss_fft_stride -Dkiss_fft_cleanup=vibe_kiss_fft_cleanup \
  -Dkiss_fft_next_fast_size=vibe_kiss_fft_next_fast_size \
  -Dkiss_fftr_alloc=vibe_kiss_fftr_alloc -Dkiss_fftr=vibe_kiss_fftr -Dkiss_fftri=vibe_kiss_fftri"

cd "$WORK"
n=0; objs=()
cxx() { echo "  CXX $(basename "$1")"; "$CLANGXX" $ARCH $CXXFLAGS $INC ${2:-} -c "$1" -o "o$n.o"; objs+=("o$n.o"); n=$((n+1)); }
cc()  { echo "  CC  $(basename "$1")"; "$CLANG"   $ARCH $CFLAGS   $INC ${2:-} -c "$1" -o "o$n.o"; objs+=("o$n.o"); n=$((n+1)); }

echo "== vibedsp (vibe_* KissFFT) =="
# ★ ONE SOURCE LIST — see vibedsp/SOURCES. Do not list .cpp files here.
#   Redirect the loop from a FD other than stdin: cxx runs the compiler, and a compiler
#   inheriting the loop's stdin would swallow the rest of the list.
while IFS= read -r f <&9; do
  case "$f" in *.cpp) ;; *) continue;; esac   # same rule as the CMake reads
  cxx "$CPP/vibedsp/$f" "$KISSPFX"
done 9< "$CPP/vibedsp/SOURCES"
cc "$CPP/vibedsp/third_party/kissfft/kiss_fft.c"  "$KISSPFX"
cc "$CPP/vibedsp/third_party/kissfft/kiss_fftr.c" "$KISSPFX"
cc "$CPP/vibedsp/third_party/pffft/pffft.c"  "$KISSPFX"   # ★ the fourth build — see vibedsp/SOURCES

echo "== shim + net + decoders =="
cxx "$CPP/local_sdr_shim.cpp"
# ★★ THE RADIO SOURCES, EVEN THOUGH iOS HAS NEITHER RADIO. Both files are written as
# "real implementation #ifdef <SDK> #else no-op stubs", and the shim REFERENCES their methods
# unconditionally — a runtime branch like useSdrplay() still emits a link-time reference. So
# omitting them does not save anything; it just fails at the link step with a wall of
# undefined SdrplaySource:: symbols (2026-07-27, first iOS build since the RSP controls
# landed). Compiling the stub side costs a few bytes and keeps the shim's one source of truth.
cxx "$CPP/sdrplay_source.cpp"
cxx "$CPP/airspyhf_source.cpp"
# ★★★ AND THE HACKRF, for the THIRD outing of the note above. The shim references
#     HackRfSource::* unconditionally (the gain ceiling reads lnaGainDb/vgaGainDb, and a fixed
#     band sets them), so the reference is emitted whether or not iOS ever sees a HackRF. It was
#     invisible until the archive was rebuilt on 2026-08-28: the committed .a predated the CALLS
#     as well as the definitions, linked cleanly, and hid the gap — exactly as fd_passing did.
#     FIVE Xcode Cloud builds failed on a wall of undefined HackRfSource:: symbols before anyone
#     looked, because a trigger that returns a run id is not a build that finished.
cxx "$CPP/hackrf_source.cpp"
# ★★★ AND THE AIRSPY R2/MINI, for the FOURTH outing of the note above — 2026-09-23, and it failed
#     the very first iOS build after the driver landed, exactly as the RSP, the HF+ and the HackRF
#     each did. The shim calls AirspySource::open/openFd unconditionally, so the reference is
#     emitted whether or not iOS can ever see one; the file's own #else branch supplies the stubs.
#     ★ The pattern is now four for four: a new radio means a new line HERE, or the next cloud
#       build dies on a wall of undefined symbols after the trigger has cheerfully returned a
#       run id. Adding the line costs a few bytes.
cxx "$CPP/airspy_source.cpp"
cxx "$CPP/net_shim.cpp"
# ★★★ fd_passing joined 2026-08-25, and its absence was a LINK error, not a compile one — the
#     shim calls vibe::sendFdTo() so the reference is emitted whether or not iOS ever passes an
#     fd. It only surfaced once the archive was rebuilt at all: the stale .a predated the CALL
#     as well as the definition, so it linked cleanly and hid the gap. Same lesson as the
#     decoders below — three build lists, one source tree.
cxx "$CPP/fd_passing.cpp"
cxx "$CPP/mdns_responder.cpp"   # hostname responder; iOS compiles it but never serves
cxx "$CPP/spyserver/spyserver_messages.cpp"
cxx "$CPP/spyserver/spyserver_client.cpp"
# ★ time_decoder joined 2026-08-11 (MSF/DCF77). iOS links a PREBUILT lib, so a decoder left
#   off this line compiles on Android and the server and is simply ABSENT on iOS — see
#   [[ios_prebuilt_dsp_lib_trap]]. Three build lists, one source tree.
for d in fsk_common rtty_rx navtex_rx rtty_auto radiofax ft8_decoder ftx_fine sstv_rx auto_notch time_decoder cw_skimmer psk_skimmer rtty_skimmer digi_modes digi_tuner digi_spotter sat_skim dsc_decoder sitor_a same_decoder selcal_decoder textmodes mt63 ale_decoder feld_hell jtty_decoder ndb_skimmer tone_id; do cxx "$CPP/decoders/$d.cpp"; done
# ★ V12: every digital-spots mode engine dropped into decoders/digimodes/ (adding a mode is one file — docs/v12/DIGITAL-SPOTS.md)
for f in "$CPP"/decoders/digimodes/*.cpp; do [ -e "$f" ] && cxx "$f"; done
# ★ V12 DRM: the OFDM receiver (local_sdr_shim.cpp includes vibe_drm_listener.h). ★★ NOT FAAD2: it is GPL-2.0+ and
#   this archive goes into the App Store app — VIBE_HAVE_FAAD2 is never defined here, and the check below enforces it.
cxx "$CPP/decoders/drm/drm_receiver.cpp"

echo "== ft8_lib (plain KissFFT) =="
for f in "$CPP"/ft8_lib/ft8/*.c "$CPP/ft8_lib/fft/kiss_fft.c" "$CPP/ft8_lib/fft/kiss_fftr.c" "$CPP/ft8_lib/common/monitor.c"; do cc "$f"; done

echo "== archive -> $OUT =="
mkdir -p "$HERE/libs"
"$LIBTOOL" -static -o "$OUT" "${objs[@]}"
echo "done: $(ls -la "$OUT" | awk '{print $5}') bytes"

# ★★★ AND CHECK THAT IT WILL LINK, HERE, RATHER THAN IN XCODE CLOUD SEVEN MINUTES LATER.
#
#  This list has now been short three times — SdrplaySource (2026-07-27), fd_passing (2026-08-25),
#  HackRfSource (2026-08-28) — and every time the symptom was the same: the archive builds
#  perfectly, the marker you grep for is present, and the LINK fails in a place that costs a whole
#  cloud build to reach. Checking the file was rebuilt proves it was rebuilt; it proves nothing
#  about whether anything can link against it.
#
#  ★★ So: every `vibe::` symbol this archive REFERENCES must also be DEFINED in it. Nothing else
#     supplies them — the pod compiles one .mm bridge and links this — so an undefined one here is
#     a failed archive with certainty, not a guess. Foreign symbols (libc++, Apple frameworks,
#     opus, kissfft) are left alone: they come from elsewhere by design.
echo "== link check =="
und=$(nm -guj "$OUT" 2>/dev/null | c++filt | grep -E '^vibe(drm)?::' | sort -u || true)
def=$(nm -gUj "$OUT" 2>/dev/null | c++filt | grep -E '^vibe(drm)?::' | sort -u || true)
missing=$(comm -23 <(printf '%s\n' "$und") <(printf '%s\n' "$def") | grep -v '^$' || true)
if [ -n "$missing" ]; then
  echo "!! this archive references vibe:: symbols it does not define — Xcode WILL fail to link:"
  printf '   %s\n' $missing | head -20
  echo "   (add the missing .cpp to the list above — see the SdrplaySource/fd_passing notes)"
  exit 1
fi
echo "link check: every vibe:: symbol referenced is also defined"

# ★★★ NO FAAD2 IN THE APP STORE BINARY (Stuart, 2026-10-26). FAAD2 is GPL-2.0-or-later with "any non-GPL usage …
#     strictly forbidden"; the server may link it (VIBE_DRM_FAAD2), this archive — which ships inside the iOS/iPadOS/Mac
#     Catalyst app — must not. A single FAAD2 symbol, defined OR referenced, fails the build here.
faad=$(nm -gj "$OUT" 2>/dev/null | grep -E 'NeAACDec|faacDec|_NeAAC' | sort -u || true)
if [ -n "$faad" ]; then
  echo "!! FAAD2 symbols in the iOS archive — it must never be in the App Store app:"; printf '   %s\n' $faad | head -10; exit 1
fi
echo "FAAD2 check: none (the App Store archive is FAAD2-free)"
rm -rf "$WORK"
