#!/bin/bash
# runref.sh <reffeed> <csdr> file.cu8 … — the reference decoder (OpenWebRX+'s csdr DSC chain, a black box) on each
# recording, both tone senses; one line per clean decode: "<file>\t<json>".
F=$1; R=$2; shift 2
for f in "$@"; do
  for inv in "" "--invert"; do
    "$F" "$f" | "$R" agc --format complex | "$R" fmdemod | "$R" lowpass 0.008333 | "$R" timingrecovery 120 14.1 10 \
      | "$R" ccir493decode $inv | "$R" dscdecode | grep -v '"error"' | sed "s|^|$(basename "$f")\t|"
  done
done
