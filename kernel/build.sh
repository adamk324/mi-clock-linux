#!/usr/bin/env bash
# Fetch, configure and build the kernel. Runs on Linux (GitHub Actions does).
#   kernel/build.sh [work dir]      results go to out/kernel
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
. "$here/source.env"
work=${1:-$here/../out/build}
dest=$here/../out/kernel
mkdir -p "$work/src" "$work/obj" "$dest"
work=$(cd "$work" && pwd); dest=$(cd "$dest" && pwd)
export ARCH=arm64 CROSS_COMPILE=${CROSS_COMPILE:-aarch64-linux-gnu-}
export KBUILD_BUILD_USER=clock KBUILD_BUILD_HOST=clock

cd "$work/src"
[ -d .git ] || git init -q
git fetch -q --depth 1 "$KERNEL_REPO" "$KERNEL_COMMIT"
git checkout -qf FETCH_HEAD
git clean -qfdx

# Our two additions: the early screen console and the device trees.
cp "$here/clockfb.c" drivers/tty/serial/clockfb.c
echo 'obj-$(CONFIG_CLOCKFB_EARLYCON) += clockfb.o' >> drivers/tty/serial/Makefile
cat >> drivers/tty/serial/Kconfig <<'K'

config CLOCKFB_EARLYCON
	bool "Early console on the Mi Smart Clock's framebuffer"
	depends on ARM64 && VT && SERIAL_CORE=y && FONT_8x16
	select SERIAL_EARLYCON
K
cp "$here"/dts/*.dts arch/arm64/boot/dts/mediatek/

make -s O="$work/obj" KCONFIG_ALLCONFIG="$here/clock.config" allnoconfig
# Kconfig drops options silently when something they need is off.
bad=0
while read -r want; do
  grep -qxF -- "$want" "$work/obj/.config" || { echo "not applied: $want"; bad=1; }
done < <(grep '^CONFIG_' "$here/clock.config")
[ $bad = 0 ] || exit 1
if grep -E '^CONFIG_(MMC|MTD|SCSI|BLK_DEV_NVME)=' "$work/obj/.config"; then
  echo "a disk driver is enabled"; exit 1
fi

dtbs=$(cd "$here/dts" && ls ./*.dts | sed 's|^\./|mediatek/|; s|dts$|dtb|')
# shellcheck disable=SC2086
make O="$work/obj" -j"$(nproc)" Image $dtbs
cp "$work/obj/arch/arm64/boot/Image" "$work/obj/System.map" "$dest/"
cp "$work/obj/.config" "$dest/config"
for d in $dtbs; do cp "$work/obj/arch/arm64/boot/dts/$d" "$dest/"; done
ls -l "$dest"
