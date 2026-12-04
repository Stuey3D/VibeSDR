#!/usr/bin/env bash
# replay-all.sh <tool> <outdir> — every hiss-ease evidence recording through tool-hiss-replay, ONE AT A TIME (silent).
set -u
T="$1"; O="$2"; A=~/VibeSDR-test-audio
mkdir -p "$O"
run() { echo "== $1"; "$T" "${@:2}"; }
run 6190   "$A/ssb-autobw-fade-2026-12-04/usb_6190000_48000.cu8" usb 4500 "$O/r6190" 0 0 nr
run v5450  "$A/offair-2026-12-02/volmet-5450.u8" usb 2800 "$O/v5450" 0 0 nr
run v5505  "$A/offair-2026-12-02/volmet-5505.u8" usb 2800 "$O/v5505" 0 0 nr
run q5399  "$A/offair-2026-12-02/ssb-5399.u8" usb 2800 "$O/q5399" 0 -500 nr
run am6130 "$A/offair-2026-12-02/am-6130.u8" am 9000 "$O/am6130"
run am6150 "$A/offair-2026-12-02/am-6150.u8" am 9000 "$O/am6150"
run sam540 "$A/am-autobw-weak-540/mw_540000_48000.cu8" sam 9000 "$O/sam540"
run sam6130f "$A/am-autobw-6130-fine/sw_6130000_48000.cu8" sam 9000 "$O/sam6130f"
run rtty   "$A/rtty-ddh47-147k3/ddh47_146000_48000.cu8" usb 3000 "$O/rtty" 0 0 nr
run navtex "$A/navtex-live-518/nv518.cu8" usb 3000 "$O/navtex" 600 0 nr
run wefax  "$A/wefax-boston/boston_6338600_48000.cu8" usb 3000 "$O/wefax" 600 0 nr
# ★★ NFM VOICE (12-04): no weak off-air NFM recording yet — vibeserver/tool-hiss-nfm.cpp makes the evidence from speech
#    (FM-modulated at several CNRs + AFSK / DTMF / 1750 Hz bursts). A real one goes here as: run <name> <iq.cu8> nfm 12500 "$O/<name>"
