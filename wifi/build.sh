#!/usr/bin/env bash
# Build out/kernel/clock-wifi and clock-bt.   CC=<arm64 Linux compiler> wifi/build.sh
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/kernel
for p in clock-wifi clock-bt; do
  ${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror -static -s "wifi/$p.c" -o "out/kernel/$p"
done
ls -l out/kernel/clock-wifi out/kernel/clock-bt
