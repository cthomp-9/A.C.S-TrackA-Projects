#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data/raw
{
 date -Is; uname -a; cat /etc/os-release; lscpu; lscpu -e=CPU,CORE,SOCKET,ONLINE; free -h; g++ --version; python3 --version; taskset -pc $$; cat build/build_flags.txt
 for f in /sys/devices/system/cpu/smt/active /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq /sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq; do if [[ -r "$f" ]]; then echo "$f: $(cat "$f")"; else echo "$f: unavailable"; fi; done
 echo 'Cache information:'; for d in /sys/devices/system/cpu/cpu0/cache/index*; do if [[ -d "$d" ]]; then paste -d' ' "$d/level" "$d/type" "$d/size"; fi; done
} | tee data/raw/system_info.txt
