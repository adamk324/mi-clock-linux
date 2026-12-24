#!/usr/bin/env bash
# Build out/kernel/clock-ui, clock-pad and clock-remote. Needs Python with Pillow 10.1 or newer.
#   CC=<arm64 Linux compiler> ui/build.sh
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/ui out/kernel
python3 -c 'import PIL' 2>/dev/null && py=python3 || py=python
$py ui/mkfont.py out/ui/font.h
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror -static -s -Iout/ui ui/clock-ui.c -o out/kernel/clock-ui -lm
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror -static -s -Iout/ui ui/clock-pad.c -o out/kernel/clock-pad
${CC:-aarch64-linux-gnu-gcc} -std=gnu11 -O2 -Wall -Wextra -Werror -static -s ui/clock-remote.c -o out/kernel/clock-remote
ls -l out/kernel/clock-ui out/kernel/clock-pad out/kernel/clock-remote
