#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data/raw
OMP_PROC_BIND=close OMP_PLACES=cores OMP_NUM_THREADS=4 ./build/benchmark validate | tee data/raw/validation.txt
