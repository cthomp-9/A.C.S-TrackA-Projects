#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ -f data/testfiles/io_dataset.bin ]] || { echo 'Run scripts/create_file.sh first' >&2; exit 1; }
command -v fio >/dev/null || { echo 'fio unavailable: sudo apt install fio' >&2; exit 1; }
FIO_V=$(fio --version 2>/dev/null || true)
[[ "$FIO_V" == fio-* ]] || { echo "Expected fio benchmark >=3; found '$FIO_V'. Install Ubuntu package: sudo apt install fio" >&2; exit 1; }
mkdir -p data/raw/io
REPS="${REPS:-5}"
RUNTIME="${RUNTIME:-8}"
RAMP="${RAMP:-2}"
FILE="$(pwd)/data/testfiles/io_dataset.bin"
FILE_SIZE=$(stat -c %s "$FILE")
# All trials are one job, synchronous pread(), one outstanding request, fixed file.
# Cache modes: warm=pre-read entire file; cold=fio invalidates file page cache at open.
for ((rep=1; rep<=REPS; rep++)); do
  for spec in 'randread 4k' 'read 1m'; do
    read -r workload bs <<< "$spec"
    for cache in $(printf 'cold\nwarm\n' | shuf); do
      for io in $(printf 'buffered\ndirect\n' | shuf); do
        if [[ "$cache" == warm ]]; then
          cat "$FILE" > /dev/null
          invalidate=0
          fio_duration=(--time_based=1 --runtime="$RUNTIME" --ramp_time="$RAMP")
        else
          # One pass through file after fio invalidates its cached pages.
          # Each file block is read once; avoids claiming a repeated run stays cold.
          invalidate=1
          fio_duration=(--time_based=0)
        fi
        if [[ "$io" == direct ]]; then direct=1; else direct=0; fi
        OUT="data/raw/io/${workload}_${bs}_${cache}_${io}_rep${rep}.json"
        echo "fio rep=$rep workload=$workload bs=$bs cache=$cache io=$io" >&2
        fio --name="a1_read" --filename="$FILE" --size="$FILE_SIZE" \
          --rw="$workload" --bs="$bs" --ioengine=psync --iodepth=1 --numjobs=1 \
          --direct="$direct" --invalidate="$invalidate" --readonly \
          --randrepeat=1 --randseed=4320 "${fio_duration[@]}" \
          --eta=never --group_reporting=1 --output-format=json --output="$OUT"
      done
    done
  done
done
printf '\nRaw fio JSON files are in data/raw/io/\n'
