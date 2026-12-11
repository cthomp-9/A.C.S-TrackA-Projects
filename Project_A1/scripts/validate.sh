#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
[[ -x bin/memory_bench ]] || bash scripts/build.sh
[[ -f data/testfiles/io_dataset.bin ]] || { echo 'Run scripts/create_file.sh first' >&2; exit 1; }
./bin/validate_io data/testfiles/io_dataset.bin
printf 'Memory correctness, normal pages: '
./bin/memory_bench small 16 2 4320
printf 'Memory correctness, huge-page request: '
./bin/memory_bench huge 16 2 4320
printf 'Interaction correctness, buffered/normal pages: '
./bin/interaction_bench small buffered data/testfiles/io_dataset.bin 16 1 4320
printf 'Interaction correctness, direct/huge-page request: '
./bin/interaction_bench huge direct data/testfiles/io_dataset.bin 16 1 4320
