#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ -x bin/interaction_bench ]] || bash scripts/build.sh
[[ -f data/testfiles/io_dataset.bin ]] || { echo 'Run scripts/create_file.sh first' >&2; exit 1; }
mkdir -p data/raw
FILE="$(pwd)/data/testfiles/io_dataset.bin"
CPU="${CPU:-$(python3 -c 'import os; print(min(os.sched_getaffinity(0)))')}"
REPS="${REPS:-5}"
SCAN_PASSES="${SCAN_PASSES:-100}"
INTERACTION_MB="${INTERACTION_MB:-256}"
SEED="${SEED:-4320}"
OUT=data/raw/interaction.csv
printf 'repetition,mode,io_mode,size_mb,passes,read_s,scan_s,total_s,anon_huge_kb,bytes_read,checksum\n' > "$OUT"
for ((rep=1; rep<=REPS; rep++)); do
  while read -r mode io; do
    # Warm the file's page cache for every trial to hold cache-state constant.
    # The direct-I/O path bypasses the cache even after this warm-up.
    cat "$FILE" > /dev/null
    echo "Interaction rep=$rep/$REPS pages=$mode I/O=$io CPU=$CPU" >&2
    line=$(taskset -c "$CPU" ./bin/interaction_bench "$mode" "$io" "$FILE" \
      "$INTERACTION_MB" "$SCAN_PASSES" "$SEED")
    printf '%d,%s\n' "$rep" "$line" >> "$OUT"
  done < <(printf 'small buffered\nsmall direct\nhuge buffered\nhuge direct\n' | shuf)
done
printf '\nRaw interaction data: %s\n' "$OUT"
