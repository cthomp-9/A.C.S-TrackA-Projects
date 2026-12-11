#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data/raw bin
bash scripts/build.sh
./bin/a3bench --validate | tee data/raw/validation.txt
# ASan and UBSan check packing, array bounds and undefined behavior.
${CXX:-g++} -O1 -g -std=c++17 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie src/main.cpp -o bin/a3san
./bin/a3san --validate 2>&1 | tee data/raw/sanitizer.txt
# Reproduce a real correctness pitfall in an intentionally broken test-only binary.
# Expected: validation exits nonzero because failed insertion dropped a live key.
${CXX:-g++} -O2 -std=c++17 -DA3_DEMO_BROKEN_ROLLBACK src/main.cpp -o bin/a3broken
if ./bin/a3broken --validate > data/raw/pitfall.txt 2>&1; then
  echo 'ERROR: broken variant unexpectedly passed'; exit 1
fi
if ! grep -q 'rollback lost existing member' data/raw/pitfall.txt; then
  cat data/raw/pitfall.txt; echo 'ERROR: unexpected broken-variant failure'; exit 1
fi
printf '\nExpected failure reproduced. Correct implementation passed the same test.\n' | tee -a data/raw/pitfall.txt
