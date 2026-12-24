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
# Each build has its own name, so that kernels and drivers cannot be mixed up.
export LOCALVERSION=-${BUILD:-${GITHUB_RUN_NUMBER:-0}}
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
	depends on ARM64 && VT && SERIAL_EARLYCON && FONT_8x16
K
cp "$here"/dts/*.dts arch/arm64/boot/dts/mediatek/

# Our device trees name only a few users of the main clocks. Without this, Linux
# would power off a PLL that the screen or the bus still needs as soon as the
# last user it knows of (a USB driver, say) lets go. PLL_AO means always on.
pll=drivers/clk/mediatek/clk-mt8167-apmixedsys.c
sed -i '/CLK_APMIXED_\(MAIN\|UNIV\)PLL,/{n; s/HAVE_RST_BAR,/HAVE_RST_BAR | PLL_AO,/}
        /CLK_APMIXED_MMPLL,/s/0, 0,$/0, PLL_AO,/' $pll
[ "$(grep -c 'PLL_AO' $pll)" = 4 ] || { echo "PLL edit failed"; exit 1; }

# The clock's firmware and Android count the time chip's years from 1968, this
# driver from 1900. Use 1968 for reading and writing, so that both agree.
rtc=drivers/rtc/rtc-mt6397.c
sed -i 's/tm->tm_year = data\[RTC_OFFSET_YEAR\];/tm->tm_year = data[RTC_OFFSET_YEAR] + 68;/
        s/data\[RTC_OFFSET_YEAR\] = tm->tm_year;/data[RTC_OFFSET_YEAR] = tm->tm_year - 68;/
        s/tm->tm_year = data\[RTC_OFFSET_YEAR\] & RTC_AL_YEA_MASK;/tm->tm_year = (data[RTC_OFFSET_YEAR] \& RTC_AL_YEA_MASK) + 68;/
        s/(tm->tm_year & RTC_AL_YEA_MASK)/((tm->tm_year - 68) \& RTC_AL_YEA_MASK)/
        s/range_min = RTC_TIMESTAMP_BEGIN_1900;/range_min = mktime64(1968, 1, 1, 0, 0, 0);/
        s/range_max = mktime64(2027, 12, 31, 23, 59, 59);/range_max = mktime64(2095, 12, 31, 23, 59, 59);/
        /start_secs = mktime64(1968, 1, 2, 0, 0, 0);/d; /set_start_time = true;/d' $rtc
[ "$(grep -c ') + 68;\|\] + 68;\|tm_year - 68\|mktime64(1968, 1, 1\|mktime64(2095' $rtc)" = 6 ] &&
  ! grep -q 'start_time' $rtc || { echo "RTC edit failed"; exit 1; }

# When the PC asks for data and none is ready, the USB controller notes an
# "underrun". Clearing that note must not take back a packet that has been loaded
# since: that lost 512 bytes now and then when the PC paused while reading.
python3 - drivers/usb/musb/musb_gadget.c <<'P'
import sys
s = open(sys.argv[1]).read()
old = """	if (csr & MUSB_TXCSR_P_UNDERRUN) {
		/* We NAKed, no big deal... little reason to care. */
"""
assert s.count(old) == 1
s = s.replace(old, """	if ((csr & MUSB_TXCSR_P_UNDERRUN) && (csr & MUSB_TXCSR_TXPKTRDY)) {
		tx_kept++;	/* a packet waits; the note can wait too */
	} else if (csr & MUSB_TXCSR_P_UNDERRUN) {
		/* We NAKed, no big deal... little reason to care. */
""")
at = s.index("/*\n * FIFO state update (e.g. data ready).")
s = s[:at] + """static unsigned int tx_kept;
module_param(tx_kept, uint, 0444);
MODULE_PARM_DESC(tx_kept, "packets that clearing an underrun would have lost");

""" + s[at:]
open(sys.argv[1], "w").write(s)
P

python3 "$here/port-wifi.py" .

make -s O="$work/obj" KCONFIG_ALLCONFIG="$here/clock.config" allnoconfig
# Kconfig drops options silently when something they need is off.
bad=0
while read -r want; do
  grep -qxF -- "$want" "$work/obj/.config" || { echo "not applied: $want"; bad=1; }
done < <(grep '^CONFIG_' "$here/clock.config")
[ $bad = 0 ] || exit 1
# The storage drivers must stay modules, so that only a deliberate step loads them.
if grep -E '^CONFIG_(MMC_MTK|MMC_BLOCK|MTD|SCSI|BLK_DEV_NVME)=y' "$work/obj/.config"; then
  echo "a disk driver is built in"; exit 1
fi

dtbs=$(cd "$here/dts" && ls ./*.dts | sed 's|^\./|mediatek/|; s|dts$|dtb|')
# shellcheck disable=SC2086
make O="$work/obj" -j"$(nproc)" Image modules $dtbs || {
  echo "== all errors in the Wi-Fi driver =="
  make -k O="$work/obj" -j"$(nproc)" drivers/misc/mediatek/ 2>&1 |
    grep -E 'In file included|inlined from|^ +from |In function|error|undefined'
  exit 1
}
cp "$work/obj/arch/arm64/boot/Image" "$work/obj/System.map" "$dest/"
cp "$work/obj/.config" "$dest/config"
rm -rf "$work/mods"
make -s O="$work/obj" INSTALL_MOD_PATH="$work/mods" INSTALL_MOD_STRIP=1 modules_install
find "$work/mods" -type l -delete
tar -C "$work/mods" -czf "$work/modules.tar.gz" lib
python3 "$here/../tools/cpio.py" "$work/modules.tar.gz" "$dest/modules.cpio"
for d in $dtbs; do cp "$work/obj/arch/arm64/boot/dts/$d" "$dest/"; done
ls -l "$dest"
