#!/usr/bin/env bash
set -euo pipefail
printf 'Timestamp: '; date -Is
printf '\nOS/kernel:\n'; uname -a; cat /etc/os-release
printf '\nCPU topology and caches:\n'; lscpu
printf '\nMemory:\n'; free -h
printf '\nCompiler:\n'; ${CXX:-g++} --version
printf '\nPython:\n'; python3 --version
python3 -c 'import pandas, matplotlib; print("pandas", pandas.__version__); print("matplotlib", matplotlib.__version__)' || true
printf '\nBuild flags: -O3 -DNDEBUG -std=c++17 -Wall -Wextra -march=native\n'
printf '\nSMT / CPU frequency policy (if visible):\n'
for f in /sys/devices/system/cpu/smt/active /sys/devices/system/cpu/cpu*/cpufreq/scaling_governor /sys/devices/system/cpu/cpu*/cpufreq/scaling_cur_freq; do
  if [[ -r "$f" ]]; then printf '%s: ' "$f"; cat "$f"; fi
done
printf '\nNo governor/SMT settings changed; if not visible, note that in report.\n'
printf '\nProcess affinity:\n'; taskset -pc $$
