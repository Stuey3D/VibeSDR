#!/bin/bash
# ddh47_bench.sh — b101 (Stuart 12-03): RTTY AUTO and the manual decoder on DWD DDH47's narrow shift (147.3 kHz LW,
# 50 Bd, 85 Hz, ITA2, 1.5 stop; USB dial 146.0 → tones ≈ 1250 / 1350 Hz), and the 170 Hz stations AUTO must still call 170.
#
#   tools/rtty-bench/ddh47_bench.sh [cpp_dir=android/app/src/main/cpp] [seeds="0 1"]
#
# Each row: synth_rtty.py (TEXT=ddh47 for 85 Hz) → rtty_wav auto / manual → score.py edits (SCORE_EDITS=1, AUTO's own
# "[RTTY auto: …]" line taken out). AUTO's choice is printed per seed.
set -u
cd "$(dirname "$0")/../.."
C=${1:-android/app/src/main/cpp}; SEEDS=${2:-0 1}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
c++ -std=c++17 -O2 -I$C -o $T/r tools/rtty-bench/rtty_wav.cpp $C/decoders/fsk_common.cpp $C/decoders/rtty_rx.cpp $C/decoders/navtex_rx.cpp $C/decoders/rtty_auto.cpp || { echo "build failed"; exit 1; }
# name | env | snr fade secs inverted | manual args (centre shift baud framing)
ROWS=(
  "DDH47 20 dB|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|20 0 90 0|1300 85 50 5N1.5"
  "DDH47 20 dB reverse|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|20 0 90 1|1300 85 50 5N1.5"
  "DDH47 10 dB|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|10 0 90 0|1300 85 50 5N1.5"
  "DDH47 5 dB|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|5 0 90 0|1300 85 50 5N1.5"
  "DDH47 2 dB|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|2 0 90 0|1300 85 50 5N1.5"
  "DDH47 0 dB|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|0 0 90 0|1300 85 50 5N1.5"
  "DDH47 15 dB fade 10|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300|15 10 90 0|1300 85 50 5N1.5"
  "DDH47 drift 0.3 Hz/s|TEXT=ddh47 BAUD=50 SHIFT=85 CF=1300 DRIFT=0.3|15 0 90 0|1300 85 50 5N1.5"
  "DDH47 at 800 Hz|TEXT=ddh47 BAUD=50 SHIFT=85 CF=800|15 0 90 0|800 85 50 5N1.5"
  "ham 45/170 15 dB|BAUD=45.45 SHIFT=170 CF=1500|15 0 90 0|1500 170 45.45 5N1.5"
  "ham 45/170 fade 20 @12|BAUD=45.45 SHIFT=170 CF=1500|12 20 90 0|1500 170 45.45 5N1.5"
  "ham 45/170 fade 20 @6|BAUD=45.45 SHIFT=170 CF=1500|6 20 90 0|1500 170 45.45 5N1.5"
  "50/170 fade 20 @10|BAUD=50 SHIFT=170 CF=1500|10 20 90 1|1500 170 50 5N1.5"
  "75/170 15 dB|BAUD=75 SHIFT=170 CF=1500|15 0 90 0|1500 170 75 5N1.5"
  "DWD 50/450 fade 20 @10|BAUD=50 SHIFT=450 CF=1000|10 20 90 1|1000 450 50 5N1.5"
)
printf '%-26s %-30s %-10s %-10s\n' "row" "AUTO chose (per seed)" "AUTO ed%" "manual ed%"
for row in "${ROWS[@]}"; do
  IFS='|' read -r name envs syn man <<< "$row"
  read -r snr fade secs inv <<< "$syn"
  chose=""; ae=0; an=0; me=0; mn=0
  for s in $SEEDS; do
    env $envs python3 tools/rtty-bench/synth_rtty.py $T/x.wav $snr $fade $secs $inv $s >/dev/null
    $T/r $T/x.wav auto 2>$T/err | grep -v '^\[RTTY auto' > $T/a.txt
    c=$(grep -o 'baud, [0-9]* Hz shift[^]]*' $T/err | head -1 | sed 's/ Hz shift/Hz/;s/baud, //'); b=$(grep -o '[0-9.]* baud' $T/err | head -1 | cut -d' ' -f1)
    chose="$chose ${b:-none}/${c:-}"
    read -r e n <<< "$(SCORE_EDITS=1 python3 tools/rtty-bench/score.py $T/a.txt $T/x.wav.txt | awk '{print $2, $4}')"
    ae=$((ae+e)); an=$((an+n))
    read -r m1 m2 m3 m4 <<< "$man"
    $T/r $T/x.wav $m1 $m2 $m3 $m4 $inv > $T/m.txt 2>/dev/null
    read -r e n <<< "$(SCORE_EDITS=1 python3 tools/rtty-bench/score.py $T/m.txt $T/x.wav.txt | awk '{print $2, $4}')"
    me=$((me+e)); mn=$((mn+n))
  done
  printf '%-26s %-30s %-10s %-10s\n' "$name" "$chose" "$(python3 -c "print(f'{100*$ae/max(1,$an):.1f} ({$an})')")" "$(python3 -c "print(f'{100*$me/max(1,$mn):.1f} ({$mn})')")"
done

# ── the real thing: Stuart's RX888, 2026-12-03 01:59 UTC, dial 146.000 kHz USB (~/VibeSDR-test-audio/rtty-ddh47-147k3) ──
R=${DDH47_IQ:-$HOME/VibeSDR-test-audio/rtty-ddh47-147k3/ddh47_146000_48000.cu8}
if [ -f "$R" ]; then
  python3 tools/rtty-bench/cu8_usb.py "$R" $T/real.wav >/dev/null
  $T/r $T/real.wav auto > $T/ra.txt 2>$T/ra.err
  RTTY_CENTRE=1 $T/r $T/real.wav 1000 85 50 5N1.5 1 > $T/rm.txt 2>$T/rm.err      # manual as the clients send it (1000 Hz)
  $T/r $T/real.wav 1000 85 50 5N1.5 1 > $T/r0.txt 2>/dev/null                    # …without the tone finder (before b101)
  n() { grep -c "$1" "$2"; }
  echo
  echo "real DDH47 (600 s): AUTO chose: $(grep -o 'RTTY auto: [^]]*' $T/ra.err | head -1) — $(n 'CQ CQ CQ DE DDH47' $T/ra.txt) callsign lines, $(n 'SEEWETTERDIENST HAMBURG' $T/ra.txt) bulletin headers"
  echo "real DDH47: manual 85/50/1.5/inverted sent at 1000 Hz: $(grep -o 'tones found at [0-9]* Hz' $T/rm.err) — $(n 'CQ CQ CQ DE DDH47' $T/rm.txt) callsign lines, $(n 'SEEWETTERDIENST HAMBURG' $T/rm.txt) headers (without the finder: $(n 'DDH47' $T/r0.txt))"
fi
