#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p bin
FLAGS=(-O2 -std=c11 -Wall -Wextra -march=native)
gcc "${FLAGS[@]}" src/memory_bench.c -o bin/memory_bench
gcc "${FLAGS[@]}" src/interaction_bench.c -o bin/interaction_bench
gcc "${FLAGS[@]}" src/validate_io.c -o bin/validate_io
printf 'Built memory_bench, interaction_bench, and validate_io.\n'
