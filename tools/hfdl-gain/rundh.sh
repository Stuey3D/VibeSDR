#!/bin/sh
# rundh.sh <file.cu8> <out.json> — dumphfdl (sample-time patched build) on one recording, the same channels as sweep.py
S=/private/tmp/claude-501/s/545421793797/scratchpad
DH=${DUMPHFDL:-$S/src/dumphfdl/build2/src/dumphfdl}
f=$1; out=$2; meta=${f%.cu8}.json
band=$(basename "$f" | cut -d- -f1)
centre=$(python3 -c "import json;print(json.load(open('$meta'))['centre']/1000)")
rate=$(python3 -c "import json;print(json.load(open('$meta'))['rate'])")
dials=$(cd "$(dirname "$0")" && python3 -c "import sweep;print(' '.join(str(k) for k in sweep.DIALS['$band']))")
rm -f "$out"
DYLD_LIBRARY_PATH=$S/prefix/lib nice -n 10 "$DH" --iq-file "$f" --sample-rate "$rate" --sample-format CU8 --centerfreq "$centre" --output decoded:json:file:path="$out" $dials > /dev/null 2>&1
