#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p data/testfiles
FILE="data/testfiles/io_dataset.bin"
FILE_MB="${FILE_MB:-1024}"
if (( FILE_MB < 256 || FILE_MB % 4 != 0 )); then
  echo 'FILE_MB must be a multiple of 4, >=256' >&2; exit 2
fi
BYTES=$((FILE_MB * 1024 * 1024))
if [[ -e "$FILE" ]]; then
  ACTUAL=$(stat -c %s "$FILE")
  if (( ACTUAL != BYTES )); then
    echo "Existing file is $ACTUAL bytes; expected $BYTES. Remove it manually or set FILE_MB accordingly." >&2
    exit 1
  fi
  echo "Reusing $FILE ($FILE_MB MiB)."
else
  echo "Creating and physically writing $FILE_MB MiB test file (not sparse)."
  dd if=/dev/urandom of="$FILE" bs=4M count=$((FILE_MB / 4)) conv=fsync status=progress
fi
ls -lh "$FILE"
