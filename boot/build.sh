#!/usr/bin/env bash
# Build out/shim.bin (clock) and out/shim-qemu.bin. Needs LLVM on PATH.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out
for v in "" -qemu; do
  def=(); [ -z "$v" ] || def=(-DQEMU)
  clang --target=aarch64-none-elf -mcpu=cortex-a35 "${def[@]}" -c boot/shim.S -o "out/shim$v.o"
  llvm-objcopy -O binary -j .text "out/shim$v.o" "out/shim$v.bin"
  rm "out/shim$v.o"
done
ls -l out/shim*.bin
