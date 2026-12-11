#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data/raw
OUT=data/raw/environment.txt
{
  date --iso-8601=seconds
  echo '===== UNAME ====='; uname -a
  echo '===== OS ====='; cat /etc/os-release
  echo '===== CPU ====='; lscpu
  echo '===== RAM ====='; free -h
  echo '===== STORAGE ====='; lsblk -o NAME,TYPE,SIZE,ROTA,MODEL,FSTYPE,MOUNTPOINTS 2>/dev/null || true
  echo '===== FILESYSTEM ====='; df -hT .
  echo '===== CPU AFFINITY ====='; taskset -pc $$
  echo '===== SMT ====='; cat /sys/devices/system/cpu/smt/active 2>/dev/null || true
  echo '===== CPU GOVERNOR ====='; cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null || echo 'not exposed (common under WSL2)'
  echo '===== TRANSPARENT HUGEPAGES ====='; cat /sys/kernel/mm/transparent_hugepage/enabled 2>/dev/null || echo 'not available'
  echo '===== THP COUNTERS ====='; grep '^thp_' /proc/vmstat 2>/dev/null || true
  echo '===== GCC ====='; gcc --version | head -1
  echo '===== FIO ====='; fio --version 2>/dev/null || echo 'not installed'
  echo '===== PYTHON ====='; python3 --version
  echo '===== BUILD FLAGS ====='; echo 'gcc -O2 -std=c11 -Wall -Wextra -march=native'
  echo '===== WSL ====='; grep -i microsoft /proc/version || echo 'not WSL (may be native Linux)'
  echo '===== GIT REVISION ====='; git rev-parse HEAD 2>/dev/null || echo 'repository not committed yet'
} | tee "$OUT"
echo "Saved $OUT"
