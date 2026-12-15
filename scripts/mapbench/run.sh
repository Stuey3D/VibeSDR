#!/bin/sh
# scripts/mapbench/run.sh [scenario…] [--inline|--stable] [--host10] — the native maps' render bench, each scenario in its own
# small node (1.5 GB cap). RTR_DIR: a folder with react-test-renderer@19.2.3 (see bench_native_maps_render.ts).
cd "$(dirname "$0")/../.." || exit 1
ALL="airsea_z5 airsea_z9 airsea_z9_sel airsea_areas navtex digi_10k digi_10k_card hfdl"
S=""; F=""
for a in "$@"; do case "$a" in --*) F="$F $a";; *) S="$S $a";; esac; done
[ -z "$S" ] && S="$ALL"
for s in $S; do
  NODE_OPTIONS="--max-old-space-size=1500" npx tsx --require ./scripts/mapbench/hook.cjs scripts/bench_native_maps_render.ts "$s" $F 2>&1 | grep -v -e deprecated -e MaxPerformance -e trace-warnings
done
