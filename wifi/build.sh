#!/usr/bin/env bash
# Build out/kernel/clock-wifi.   CC=<arm64 Linux compiler> wifi/build.sh
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/kernel
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror -static -s wifi/clock-wifi.c -o out/kernel/clock-wifi
ls -l out/kernel/clock-wifi
