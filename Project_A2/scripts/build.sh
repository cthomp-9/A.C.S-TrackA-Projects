#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
flags=(-O3 -std=c++17 -Wall -Wextra -mavx2 -mfma -fopenmp -fno-tree-vectorize -fno-tree-slp-vectorize -ffp-contract=off)
g++ "${flags[@]}" src/benchmark.cpp -o build/benchmark
printf 'g++ %s src/benchmark.cpp -o build/benchmark\n' "${flags[*]}" | tee build/build_flags.txt
