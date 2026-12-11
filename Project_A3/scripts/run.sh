#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mode=${1:-full}
case "$mode" in
  quick) dest=data/quick; reps=${2:-1} ;;
  full) dest=data/raw; reps=${2:-3} ;;
  *) echo 'Usage: bash scripts/run.sh [quick|full] [repetitions]'; exit 1;;
esac
mkdir -p "$dest"
bash scripts/build.sh | tee "$dest/build_flags.txt"
CPU=${CPU:-$(python3 -c 'import os; print(min(os.sched_getaffinity(0)))')}
{
  bash scripts/environment.sh
  echo "Pinned benchmark logical CPU: $CPU"
  echo "Repetitions: $reps; Mode: $mode; Threads: 1; deterministic varied seeds"
} > "$dest/environment.txt"
# Pipefail makes any benchmark error fail the script.
taskset -c "$CPU" ./bin/a3bench "--$mode" "$dest" "$reps" | tee "$dest/run.log"
