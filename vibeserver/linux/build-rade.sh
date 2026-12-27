#!/usr/bin/env bash
# build-rade.sh <rade_c dir> <opus dir> <freedv-backend 1.x dir> <freedv-backend 2.0 dir> <prefix> — FreeDV's RADE V1 AND V2
# RECEIVERS as one static archive, for VibeServer. V12, 2026-11-16 (V1); V2 2026-12-25 (FreeDV 3.0, GitHub #95) —
# docs/v12/FREEDV.md ("RADE").
#
# Called by vibeserver/linux/build-deps.sh (every Linux profile) and vibeserver/mac/build-deps.sh (both Mac arches), with
# CC / CXX / AR and CFLAGS already set for the target, after each caller has unpacked SHA-256-checked tarballs:
#   rade_c          github.com/freedv/rade_c          BSD-2-Clause   the RADE V1 and V2 modems, decoders and their weights
#   opus            downloads.xiph.org opus-1.6.1     BSD-3-Clause   the DNN layer code and the FARGAN vocoder + weights
#   freedv-backend  github.com/freedv/freedv-backend  BSD-2-Clause   the callsign (reliable text): 1.x = V1's end-of-over
#                                                                    frame, 2.0 = V2's streamed bits (2.0 dropped V1's)
#
# Output:
#   <prefix>/lib/librade_vibe.a       THE RECEIVER — what the server links. One relocatable object whose ONLY global
#                                     symbols are vrade_rx_* / vrade_rx2_* / vrade_bench_* / vrade_text*_ (vibe_rade.h); all else
#                                     is made local, so its copy of Opus's nnet / FARGAN code can never collide with the
#                                     libopus.a the server already links (or with the transmitter archive below).
#   <prefix>/lib/librade_vibe_tx.a    the transmitter, for the tests only (vrade_tx_*) — the encoder's weights and Opus's
#                                     feature extractor stay out of the server binary.
#   <prefix>/include/vibe_rade.h
#   <prefix>/share/licences/LICENSE.rade_c, COPYING.opus, LICENSE.freedv-backend
#
# ★★ SIMD: RUNTIME DISPATCH (V12, 2026-11-16 — FREEDV.md "SIMD"). One archive runs the best of Opus's own DNN builds the
#    CPU has, chosen once by Opus's own detection (OPUS_HAVE_RTCD; opus_select_arch: CPUID / /proc/cpuinfo / sysctl):
#      x86 (amd64, and i386 at the package's -msse2 floor)   SSE2 → SSE4.1 → AVX2+FMA       (dnn/x86/nnet_{sse2,sse4_1,avx2}.c)
#      arm64                                                 NEON → NEON + int8 dot product (dnn/arm/nnet_{neon,dotprod}.c)
#      armhf (-mfpu=neon-vfpv4)                              NEON → dot product (an A76-class core on a 32-bit OS; never a Pi 2)
#      no SSE2 / no NEON (ARMv6)                             the scalar code, no dispatch — exactly as before
#    The floors do not move: each dearer tier is its own object, reached only when the CPU says it has the instructions,
#    so nothing here needs AVX2 (or the dot product) to run. The CALLER's CFLAGS still carry the floor, as for every library.
#    ★ The crux: rade_c's rade_rx.c passes a HARD-CODED `int arch = 0` to its decoder, so dispatch alone would change nothing
#      there. A copy of rade_rx.c takes its arch from vrade_rx_arch() (rade/vibe_rade_arch.c) and FARGAN is given the same
#      number; the line is checked, not assumed, like nnet.c's. VIBE_RADE_ARCH (tests only) forces a lower path.
# ★ Weights: Opus's debug float copies are left out (DISABLE_DEBUG_FLOAT, Opus's own default), the int8 sets are used.
# ★★ RADE V2 (2026-12-25): rade_c 2.0 calls V1 and V2 "stable waveforms" (a change is a new mode), and FreeDV 3.0 moved
#    everyone to V2. Its decoder needs 1792 conv inputs — under the 2048 V1 already raised nnet.c to.
# ★★ FLOAT WEIGHTS for RADE's own networks, as upstream: rade_c 2.0's model files #undef DISABLE_DEBUG_FLOAT after
#    config.h ("this keeps the float weights used today"), and Opus computes with the float set when it is there — so we
#    decode with the numbers FreeDV itself does. FARGAN's (Opus's) stay int8, as before.
set -euo pipefail
RC="${1:?rade_c}"; OP="${2:?opus}"; FB="${3:?freedv-backend 1.x}"; FB2="${4:?freedv-backend 2.0}"; PREFIX="${5:?prefix}"
: "${CC:?CC}" "${CXX:?CXX}" "${AR:?AR}"
HERE="$(cd "$(dirname "$0")" && pwd)"
WRAP="${RADE_WRAP:-$HERE/rade}"   # ★ our wrapper sources (vibe_rade.h, .c): beside this script, so the build images can COPY them
B="$(mktemp -d)"; trap 'rm -rf "$B"' EXIT
JOBS="${JOBS:-4}"

# ── FreeDV's reliable-text files, with a stand-in for the logging header they include ────────────────────────────────
mkdir -p "$B/fb/pipeline" "$B/fb/util/logging"
for f in rade_text.cpp rade_text.h ldpc_decode.cpp ldpc_decode.h ldpc_encode.cpp ldpc_encode.h HRA_56_56.h; do
  cp "$FB/src/pipeline/$f" "$B/fb/pipeline/"
done
cat > "$B/fb/util/logging/ulog.h" <<'EOF'
/* VibeSDR: rade_text.cpp's logging is diagnostics only — silenced here (the server has its own log). */
#pragma once
#define log_info(...) ((void)0)
#define log_debug(...) ((void)0)
#define log_warn(...) ((void)0)
#define log_error(...) ((void)0)
EOF

# ★★ …and 2.0's (V2): rade_text.cpp with its LDPC code header and the two util headers it includes. Its API is renamed
#    vrade_t2_* as it is compiled (T2_RENAME) and it is linked into its own object first (text2, below).
mkdir -p "$B/fb2/pipeline" "$B/fb2/util/logging"
for f in rade_text.cpp rade_text.h ldpc_code.h HRA_56_56.h; do cp "$FB2/src/pipeline/$f" "$B/fb2/pipeline/"; done
for f in audio_spin_mutex.h freedv_sanitizers.h; do cp "$FB2/src/util/$f" "$B/fb2/util/"; done
cp "$B/fb/util/logging/ulog.h" "$B/fb2/util/logging/ulog.h"
T2_RENAME=()
for fn in create destroy generate_tx_string tx_next_symbol set_rx_callback rx_symbol enable_stats_output rx_reset \
          enable_rx_combining enable_rx_combine_confirm; do T2_RENAME+=(-Drade_text_$fn=vrade_t2_$fn); done
# ★ Opus's config.h, which rade_c 2.0 includes everywhere: the configuration is on our command lines instead
mkdir -p "$B/cfg"
echo "/* VibeSDR: build-rade.sh passes the configuration on the command line (DEFS, DNN_DEFS) */" > "$B/cfg/config.h"

# ★ rade_c LAST: it carries its own kiss_fft.h (for a test tool), which must not shadow Opus's celt/kiss_fft.h
# ★★★ OUR ONE CHANGE TO OPUS, AND WHY: RADE V1's decoder has convolution layers with up to 1536 inputs
#     (RADE_MAX_CONV_INPUTS), but Opus 1.6.1 sizes compute_generic_conv1d's stack buffer for its own models only —
#     IMAX(DRED_MAX_CONV_INPUTS, 1024) = 1024 floats. Unchanged, the decoder writes past it (found 2026-11-16: ASan,
#     memcpy-param-overlap in compute_generic_conv1d, then an abort). rade_c's own build makes the same change to the Opus
#     it pins (src/opus-nnet.c.diff: 2048). A COPY of nnet.c is changed and compiled; the line is checked, not assumed.
mkdir -p "$B/opus"
sed 's/^#define MAX_CONV_INPUTS_ALL .*$/#define MAX_CONV_INPUTS_ALL 2048  \/\* VibeSDR: RADE V1 needs 1536, V2 1792 (build-rade.sh) \*\//' \
    "$OP/dnn/nnet.c" > "$B/opus/nnet.c"
[ "$(grep -c '^#define MAX_CONV_INPUTS_ALL 2048' "$B/opus/nnet.c" || true)" -eq 1 ] \
  || { echo "!! Opus nnet.c: MAX_CONV_INPUTS_ALL not found to raise — refusing (RADE would overrun its stack)"; exit 1; }

# ★ rade_c 2.0 asks opus_select_arch() itself (rx->arch, both receivers); the wrapper overrides it with vrade_rx_arch()
#   after each init — the same path, but one the tests' VIBE_RADE_ARCH can lower. (rade_c 1.x hard-coded 0 here, which
#   this script used to patch.)

# ── which SIMD family this target is, asked of the compiler with the caller's flags (FREEDV.md "SIMD") ────────────────
PRE="$($CC ${CFLAGS:-} -dM -E -x c /dev/null)"
has() { case "$PRE" in *"#define $1 "*) return 0 ;; *) return 1 ;; esac; }
DNN_DEFS=(); DNN_C=(); ISA=scalar
if { has __x86_64__ || has __i386__; } && has __SSE2__; then
  ISA=x86
  # ★ SSE/SSE2 presumed (the package floor); SSE4.1 and AVX2+FMA only when CPUID says so. CPU_INFO_BY_C: <cpuid.h>.
  DNN_DEFS=(-DOPUS_HAVE_RTCD -DCPU_INFO_BY_C -DOPUS_X86_MAY_HAVE_SSE -DOPUS_X86_PRESUME_SSE -DOPUS_X86_MAY_HAVE_SSE2
            -DOPUS_X86_PRESUME_SSE2 -DOPUS_X86_MAY_HAVE_SSE4_1 -DOPUS_X86_MAY_HAVE_AVX2)
  DNN_C=("$OP/celt/x86/x86cpu.c" "$OP/dnn/x86/x86_dnn_map.c" "$OP/dnn/x86/nnet_sse2.c" "$OP/dnn/x86/nnet_sse4_1.c"
         "$OP/dnn/x86/nnet_avx2.c")
elif has __aarch64__; then
  ISA=arm64
  DNN_DEFS=(-DOPUS_HAVE_RTCD -DOPUS_ARM_MAY_HAVE_NEON_INTR -DOPUS_ARM_PRESUME_NEON_INTR -DOPUS_ARM_PRESUME_AARCH64_NEON_INTR
            -DOPUS_ARM_MAY_HAVE_NEON -DOPUS_ARM_MAY_HAVE_DOTPROD)
  DNN_C=("$OP/celt/arm/armcpu.c" "$OP/dnn/arm/arm_dnn_map.c" "$OP/dnn/arm/nnet_neon.c" "$OP/dnn/arm/nnet_dotprod.c")
elif has __arm__ && has __ARM_NEON; then
  ISA=armhf
  DNN_DEFS=(-DOPUS_HAVE_RTCD -DOPUS_ARM_MAY_HAVE_NEON_INTR -DOPUS_ARM_PRESUME_NEON_INTR -DOPUS_ARM_MAY_HAVE_NEON
            -DOPUS_ARM_MAY_HAVE_DOTPROD)
  DNN_C=("$OP/celt/arm/armcpu.c" "$OP/dnn/arm/arm_dnn_map.c" "$OP/dnn/arm/nnet_neon.c" "$OP/dnn/arm/nnet_dotprod.c")
fi
echo "==> RADE DNN code: $ISA$([ "$ISA" = scalar ] || echo ' (runtime dispatch)')"

INC=(-I"$B/cfg" -I"$OP/include" -I"$OP/celt" -I"$OP/silk" -I"$OP/dnn" -I"$OP" -I"$B/fb/pipeline" -I"$WRAP" -I"$RC/src")
DEFS=(-DOPUS_BUILD -DUSE_ALLOCA -DHAVE_LRINT -DHAVE_LRINTF -DDISABLE_DEBUG_FLOAT -DNDEBUG)
FLAGS=(-O2 -fPIC -w -ffunction-sections -fdata-sections)
# ★ The TARGET's object format, asked of the compiler — never the host's `uname`: the Android build (sdr-kit/
#   build-rade-android.sh) runs this on a Mac and makes ELF objects for Android (V12, 2026-11-20).
MACHO=0; if has __APPLE__; then MACHO=1; fi
[ "$MACHO" = 1 ] || FLAGS+=(-Wa,--noexecstack)

COMMON_C=("$RC/src/rade_dsp.c" "$RC/src/rade_ofdm.c" "$RC/src/rade_v2_ofdm.c" "$RC/src/rade_bpf.c"
          "$B/opus/nnet.c" "$OP/dnn/nnet_default.c" ${DNN_C[@]+"${DNN_C[@]}"} "$WRAP/vibe_rade_arch.c"
          "$OP/dnn/parse_lpcnet_weights.c" "$OP/dnn/freq.c" "$OP/dnn/burg.c" "$OP/dnn/lpcnet_tables.c"
          "$OP/celt/kiss_fft.c" "$OP/celt/mathops.c" "$OP/celt/celt_lpc.c" "$OP/celt/pitch.c" "$OP/celt/entcode.c")
COMMON_CXX=("$B/fb/pipeline/rade_text.cpp" "$B/fb/pipeline/ldpc_decode.cpp" "$B/fb/pipeline/ldpc_encode.cpp")
RX_C=("$RC/src/rade_acq.c" "$WRAP/vibe_rade_acq.c" "$RC/src/rade_rx.c" "$RC/src/rade_dec.c" "$RC/src/rade_dec_data.c"
      "$RC/src/rade_rx_v2.c" "$RC/src/rade_dec_v2.c" "$RC/src/rade_dec_v2_data.c"
      "$RC/src/rade_sync.c" "$RC/src/rade_sync_data.c"
      "$OP/dnn/fargan.c" "$OP/dnn/fargan_data.c" "$WRAP/vibe_rade.c" "$WRAP/vibe_rade_v2.c")
TX_C=("$RC/src/rade_tx.c" "$RC/src/rade_enc.c" "$RC/src/rade_enc_data.c"
      "$RC/src/rade_tx_v2.c" "$RC/src/rade_enc_v2.c" "$RC/src/rade_enc_v2_data.c"
      "$OP/dnn/lpcnet_enc.c" "$OP/dnn/pitchdnn.c" "$OP/dnn/pitchdnn_data.c" "$WRAP/vibe_rade_tx.c" "$WRAP/vibe_rade_tx2.c")
# ★ V2's text (freedv-backend 2.0), its own object first (see partial() and text2 below)
T2_CXX=("$B/fb2/pipeline/rade_text.cpp")

# ★ every object compiled once, in parallel (the two weight files are ~24 MB of C each and dominate)
# ★★ The pilot search (vibe_rade_acq.c): rade_c's rade_acq_detect_pilots is renamed where it is defined and ours takes its
#    name — the same arithmetic in a register-friendly loop order, written in NEON and SSE2 by hand (GCC vectorised none of
#    them; see that file: the search was 3× the cost of decoding), at -O3. -fno-math-errno lets the |Dt| loop vectorise;
#    nothing there reads errno.
# ★★ DNN dispatch: Opus's layer code, its tables and its CPU detection — and our arch helper — get the RTCD defines; nothing
#    else does (fargan.c, pitch.c and the rest keep the plain build, so celt's own pitch dispatch is never pulled in).
#    Each dearer tier gets its ISA flags on ITS file only, as Opus's own build does. ★ arm64's NEON tier and the C table
#    entries are built for plain ARMv8-A: Apple's clang turns the dot product on by default, which would make "neon" the
#    dot-product code and leave nothing to fall back to or compare against.
compile() {   # compile <src> <obj>
  local extra=()
  case "$1" in
    */rade_acq.c)       extra=(-Drade_acq_detect_pilots=vrade_upstream_acq_detect_pilots -Drade_acq_check_pilots=vrade_upstream_acq_check_pilots) ;;
    */vibe_rade_acq.c)  extra=(-O3 -fno-math-errno) ;;
    */nnet.c|*/x86cpu.c|*/x86_dnn_map.c|*/armcpu.c|*/arm_dnn_map.c|*/vibe_rade_arch.c|*/rade_rx.c|*/rade_rx_v2.c|*/rade_tx.c|*/rade_tx_v2.c)
                        extra=(${DNN_DEFS[@]+"${DNN_DEFS[@]}"}) ;;   # ★ rade_c 2.0's opus_select_arch() calls: the real one
    */nnet_default.c|*/nnet_neon.c)
      extra=(${DNN_DEFS[@]+"${DNN_DEFS[@]}"}); [ "$ISA" != arm64 ] || extra+=(-march=armv8-a) ;;
    */nnet_sse2.c)      extra=("${DNN_DEFS[@]}" -msse2) ;;
    */nnet_sse4_1.c)    extra=("${DNN_DEFS[@]}" -msse4.1) ;;
    */nnet_avx2.c)      extra=("${DNN_DEFS[@]}" -mavx -mfma -mavx2) ;;
    */nnet_dotprod.c)
      extra=("${DNN_DEFS[@]}" -march=armv8.2-a+dotprod); [ "$ISA" != armhf ] || extra+=(-mfpu=neon-fp-armv8) ;;
  esac
  case "$1" in
    */fb2/*.cpp) $CXX ${CXXFLAGS:-${CFLAGS:-}} -std=c++17 "${DEFS[@]}" -I"$B/fb2/pipeline" "${FLAGS[@]}" "${T2_RENAME[@]}" -c "$1" -o "$2" ;;
    *.cpp) $CXX ${CXXFLAGS:-${CFLAGS:-}} -std=c++17 "${DEFS[@]}" "${INC[@]}" "${FLAGS[@]}" -c "$1" -o "$2" ;;
    *)     $CC ${CFLAGS:-} -std=gnu11 "${DEFS[@]}" "${INC[@]}" "${FLAGS[@]}" ${extra[@]+"${extra[@]}"} -c "$1" -o "$2" ;;
  esac
}
export -f compile; export CC CXX CFLAGS CXXFLAGS 2>/dev/null || true
# ★ two rade_text.cpp (1.x and 2.0): the 2.0 copy's object is named for its folder
objname() { local b; b="$(basename "$1")"; case "$1" in */fb2/*) b="t2_$b" ;; esac; echo "$B/o/${b%.*}.o"; }
mkdir -p "$B/o"
ALL=("${COMMON_C[@]}" "${COMMON_CXX[@]}" "${RX_C[@]}" "${TX_C[@]}" "${T2_CXX[@]}")
pids=(); fail=0
for s in "${ALL[@]}"; do
  [ -f "$s" ] || { echo "!! missing source $s"; exit 1; }
  compile "$s" "$(objname "$s")" &
  pids+=($!)
  if [ "${#pids[@]}" -ge "$JOBS" ]; then wait "${pids[0]}" || fail=1; pids=("${pids[@]:1}"); fi
done
for p in "${pids[@]}"; do wait "$p" || fail=1; done
[ "$fail" -eq 0 ] || { echo "!! RADE compile failed"; exit 1; }

objs() { local o=(); for s in "$@"; do o+=("$(objname "$s")"); done; echo "${o[@]}"; }

# ── one relocatable object per archive, only vrade_* left global ───────────────────────────────────────────────────
partial() {   # partial <out.o> <keep-prefix regex> <objects...>
  local out="$1" keep="$2"; shift 2
  if [ "$MACHO" = 1 ]; then
    "$NM" -g --defined-only "$@" 2>/dev/null | awk '{print $3}' | grep -E "^_($keep)" | sort -u > "$B/keep.txt"
    $CC -r -nostdlib -Wl,-exported_symbols_list,"$B/keep.txt" -o "$out" "$@"
  else
    "$NM" -g --defined-only "$@" 2>/dev/null | awk 'NF>=3 {print $3}' | grep -E "^($keep)" | sort -u > "$B/keep.txt"
    # ★★ --force-group-allocation: the C++ files' inline functions (std::vector<float>'s destructor, the LDPC graph's
    #    constructor) are COMDAT groups, and so are the server's own copies of the same ones. Left as groups, the final
    #    link keeps ONE copy per name and throws the other away — and if it threw ours away, the code our now-local
    #    symbols name is gone ("defined in discarded section", seen 2026-11-16 linking the two archives together).
    #    Dissolved here, they are ordinary local sections of this one object and can never be discarded for another's.
    #    GNU ld itself (the toolchain's, beside its nm), not the compiler driver: ARMv6's clang links with lld 14, which
    #    has no --force-group-allocation; binutils' ld has had it since 2.29.
    # ★★ LLVM's ld.lld (the Android NDK's, 18) has no --force-group-allocation: there the groups are dissolved first, one
    #    copy of each object at a time, by deleting its SHT_GROUP sections (llvm-objcopy then clears every member's
    #    SHF_GROUP flag) — the same result: ordinary sections that no other object's copy can displace. Checked below.
    local ldr="${LD_R:-${NM%nm}ld}"
    if [ "$("$ldr" --help 2>/dev/null | grep -c -- '--force-group-allocation' || true)" -gt 0 ]; then
      "$ldr" -r --force-group-allocation -o "$out" "$@"
    else
      local dg=() o n=0
      mkdir -p "$B/dg"
      for o in "$@"; do n=$((n + 1)); "${OBJCOPY:-objcopy}" --remove-section=.group "$o" "$B/dg/$n.o"; dg+=("$B/dg/$n.o"); done
      "$ldr" -r -o "$out" "${dg[@]}"
      rm -rf "$B/dg"
      [ "$("${READELF:-${NM%nm}readelf}" -g "$out" 2>/dev/null | grep -c 'COMDAT group' || true)" -eq 0 ] \
        || { echo "!! $out still has COMDAT groups — refusing (see partial())"; exit 1; }
    fi
    "${OBJCOPY:-objcopy}" --keep-global-symbols="$B/keep.txt" "$out"
  fi
}
: "${NM:=nm}"
mkdir -p "$PREFIX/lib" "$PREFIX/include" "$PREFIX/share/licences"
# ★ The C++ (reliable text, LDPC) is in the RECEIVER only, once: the transmitter asks the receiver's archive for its
#   end-of-over bits (vrade_text_eoo_bits). (COMDAT groups: see partial().)
# ★★ V2's text FIRST, on its own: freedv-backend 2.0's rade_text.cpp, whose only globals left are its renamed API
#    (vrade_t2_*) — its C++ internals are local before they ever meet 1.x's copy (same names, different code).
partial "$B/text2.o" 'vrade_t2_' $(objs "${T2_CXX[@]}")
partial "$B/rade_rx.o" 'vrade_rx_|vrade_rx2_|vrade_bench_|vrade_text_|vrade_text2_' $(objs "${COMMON_C[@]}" "${COMMON_CXX[@]}" "${RX_C[@]}") "$B/text2.o"
partial "$B/rade_tx.o" 'vrade_tx_|vrade_tx2_' $(objs "${COMMON_C[@]}" "${TX_C[@]}")
rm -f "$PREFIX/lib/librade_vibe.a" "$PREFIX/lib/librade_vibe_tx.a"
"$AR" rcs "$PREFIX/lib/librade_vibe.a" "$B/rade_rx.o"
"$AR" rcs "$PREFIX/lib/librade_vibe_tx.a" "$B/rade_tx.o"
cp "$WRAP/vibe_rade.h" "$PREFIX/include/"
cp "$RC/LICENSE" "$PREFIX/share/licences/LICENSE.rade_c"
cp "$OP/COPYING" "$PREFIX/share/licences/COPYING.opus"
# ★ one licence file for both copies: 2.0's is 1.x's BSD-2-Clause word for word, with a note that third-party code keeps its own
cp "$FB2/LICENSE" "$PREFIX/share/licences/LICENSE.freedv-backend"

# ★★ THE FEATURE, AND THE ISOLATION: the receiver's entry points are there, and NOTHING but vrade_* is global — an
#    unprefixed compute_generic_dense here would collide with (or silently replace) libopus.a's at the server's link.
for a in librade_vibe librade_vibe_tx; do
  g="$("$NM" -g --defined-only "$PREFIX/lib/$a.a" 2>/dev/null | awk 'NF>=3 {print $3}' | grep -v -E '^_?vrade_' | grep -v -E '^__x86\.get_pc_thunk\.' || true)"
  [ -z "$g" ] || { echo "!! $a.a defines globals other than vrade_*:"; echo "$g" | head; exit 1; }
done
# ★ …and nothing of Opus or RADE is left UNdefined: it would bind to libopus.a's copy at the server's link (or not link)
for a in librade_vibe librade_vibe_tx; do
  u="$("$NM" -u "$PREFIX/lib/$a.a" 2>/dev/null | awk 'NF && $NF !~ /:$/ {print $NF}' | grep -E '^_?(silk_|celt_|opus_|compute_|fargan|lpcnet|pitchdnn|rade_|linear_init|conv2d_init|parse_weights|kiss_|burg|ldpc|DNN_|vrade_rx_arch)' || true)"
  [ -z "$u" ] || { echo "!! $a.a leaves Opus/RADE symbols undefined:"; echo "$u" | sort -u | head; exit 1; }
done
for f in vrade_rx_process vrade_rx2_process; do
  [ "$("$NM" -g --defined-only "$PREFIX/lib/librade_vibe.a" | grep -c -E " T _?$f\$" || true)" -gt 0 ] \
    || { echo "!! librade_vibe.a has no $f — refusing"; exit 1; }
done
# ★ …and every tier the dispatch table names is INSIDE the receiver (as local code): a missing tier would be a table entry
#   pointing at nothing, or a build that quietly never leaves C.
case "$ISA" in
  x86)         tiers="compute_linear_sse2 compute_linear_sse4_1 compute_linear_avx2 opus_select_arch" ;;
  arm64|armhf) tiers="compute_linear_neon compute_linear_dotprod opus_select_arch" ;;
  *)           tiers="" ;;
esac
for t in $tiers; do
  "$NM" "$PREFIX/lib/librade_vibe.a" 2>/dev/null | grep -E " [Tt] _?$t\$" >/dev/null \
    || { echo "!! librade_vibe.a has no $t — the $ISA dispatch is incomplete; refusing"; exit 1; }
done
ls -l "$PREFIX/lib/librade_vibe.a" "$PREFIX/lib/librade_vibe_tx.a"
echo "==> RADE V1 + V2 receivers built (librade_vibe.a, DNN: $ISA)"
