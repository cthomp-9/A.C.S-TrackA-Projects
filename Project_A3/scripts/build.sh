#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p bin
CXX=${CXX:-g++}
FLAGS=(-O3 -DNDEBUG -std=c++17 -Wall -Wextra -march=native)
"$CXX" "${FLAGS[@]}" src/main.cpp -o bin/a3bench
printf 'Compiler: %s\nFlags: %s\n' "$CXX" "${FLAGS[*]}"
