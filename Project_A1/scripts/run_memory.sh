#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ -x bin/memory_bench ]] || bash scripts/build.sh
mkdir -p data/raw
CPU="${CPU:-$(python3 -c 'import os; print(min(os.sched_getaffinity(0)))')}"
REPS="${REPS:-5}"
SEED="${SEED:-4320}"
OUT=data/raw/memory.csv
printf 'repetition,mode,size_mb,passes,accesses,elapsed_s,ns_per_access,anon_huge_kb,minor_faults_setup,major_faults_setup,minor_faults_walk,major_faults_walk,maxrss_kb,final_index\n' > "$OUT"
for ((rep=1; rep<=REPS; rep++)); do
  for mb in 16 128 512; do
    pages=$((mb * 256))
    passes=$(((15000000 + pages - 1) / pages))
    for mode in $(printf 'small\nhuge\n' | shuf); do
      echo "Memory run $rep/$REPS: mode=$mode size=${mb}MiB passes=$passes CPU=$CPU" >&2
      line=$(taskset -c "$CPU" ./bin/memory_bench "$mode" "$mb" "$passes" "$SEED")
      printf '%d,%s\n' "$rep" "$line" >> "$OUT"
    done
  done
done
printf '\nRaw data: %s\n' "$OUT"
