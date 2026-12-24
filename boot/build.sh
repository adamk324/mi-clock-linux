#!/usr/bin/env bash
# Build out/kernel/shim.bin (clock), out/shim-qemu.bin out/kernel/clock-boot and clock-super.
#   CC=<arm64 Linux compiler> OBJCOPY=<objcopy> boot/build.sh
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p out/kernel
cc=${CC:-aarch64-linux-gnu-gcc}
for v in "" -qemu; do
  def=(); to=out/kernel/shim.bin
  [ -z "$v" ] || { def=(-DQEMU); to=out/shim-qemu.bin; }
  $cc -mcpu=cortex-a35 "${def[@]}" -c boot/shim.S -o "out/shim$v.o"
  ${OBJCOPY:-aarch64-linux-gnu-objcopy} -O binary -j .text "out/shim$v.o" "$to"
  rm "out/shim$v.o"
done
$cc -std=gnu11 -O2 -Wall -Wextra -Werror -static -s boot/clock-boot.c -o out/kernel/clock-boot
$cc -std=gnu11 -O2 -Wall -Wextra -Werror -static -s boot/clock-super.c -o out/kernel/clock-super
ls -l out/kernel/shim.bin out/shim-qemu.bin out/kernel/clock-boot
