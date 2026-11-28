#!/bin/bash
# bench-gpufft-run.sh <bench args...> — run bench-gpufft at nice 19 on a Pi while sampling the V3D / ARM clocks and the
# PMIC rails every 0.5 s (read-only vcgencmd; changes nothing). Prints the bench output, then the clock histogram and
# the mean PMIC total power (sum of every rail's I × V) over the run. b98-gpu-fft exploration, 2026-11-28.
cd "$(dirname "$0")"
: > clk.log; : > pwr.log
(
  while true; do
    echo "$(vcgencmd measure_clock v3d | cut -d= -f2) $(vcgencmd measure_clock arm | cut -d= -f2) $(vcgencmd measure_temp | cut -d= -f2)" >> clk.log
    vcgencmd pmic_read_adc | awk '/current/ {split($2,a,"="); c[$1]=a[2]+0} /volt/ {split($2,a,"="); v[$1]=a[2]+0}
      END { t=0; core=0; for (k in c) { b=k; sub(/_A$/,"",b); if ((b"_V") in v) { p=c[k]*v[b"_V"]; t+=p; if (b=="VDD_CORE") core=p } } printf "%.3f %.3f\n", t, core }' >> pwr.log
    sleep 0.5
  done
) &
SAMPLER=$!
timeout 900 nice -n 19 ./bench-gpufft "$@"
kill $SAMPLER 2>/dev/null; wait $SAMPLER 2>/dev/null
echo "--- v3d MHz (count): $(awk '{print int($1/1e6)}' clk.log | sort -n | uniq -c | sort -rn | head -4 | tr -s ' \n' ' ')"
echo "--- arm MHz (count): $(awk '{print int($2/1e6)}' clk.log | sort -n | uniq -c | sort -rn | head -4 | tr -s ' \n' ' ')"
awk '{t+=$1; c+=$2; n++} END { if (n) printf "--- PMIC mean over %d samples: total %.3f W, VDD_CORE %.3f W\n", n, t/n, c/n }' pwr.log
