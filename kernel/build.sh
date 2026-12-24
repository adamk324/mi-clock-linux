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

# Our additions: the early screen console, the display driver and the device trees.
cp "$here/clockfb.c" drivers/tty/serial/clockfb.c
echo 'obj-$(CONFIG_CLOCKFB_EARLYCON) += clockfb.o' >> drivers/tty/serial/Makefile
cat >> drivers/tty/serial/Kconfig <<'K'

config CLOCKFB_EARLYCON
	bool "Early console on the Mi Smart Clock's framebuffer"
	depends on ARM64 && VT && SERIAL_EARLYCON && FONT_8x16
K
cp "$here/clockdrm.c" drivers/gpu/drm/tiny/clockdrm.c
echo 'obj-$(CONFIG_DRM_CLOCK) += clockdrm.o' >> drivers/gpu/drm/tiny/Makefile
cat >> drivers/gpu/drm/tiny/Kconfig <<'K'

config DRM_CLOCK
	tristate "Mi Smart Clock display, as the bootloader leaves it"
	depends on DRM && OF && HAS_IOMEM
	select DRM_KMS_HELPER
	select DRM_GEM_DMA_HELPER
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

# The GPU driver starts the GPU's own (MIPS) processor only where physical addresses
# have more than 32 bits. Here they have 32: then the processor wants the physical
# address of its registers. (Imagination's own driver does it like this, under the
# MIT licence. Its second special case is memory at 0x1fc00000, which we do not have.)
python3 - drivers/gpu/drm/imagination/pvr_fw_mips.c <<'P'
import sys
s = open(sys.argv[1]).read()
for old, new in (
    ("""	/* Currently MIPS FW only supported with physical bus width > 32 bits. */
	if (WARN_ON(phys_bus_width <= 32))
		return -EINVAL;

""", ""),
    ("""		       (ROGUE_MIPSFW_REGISTERS_VIRTUAL_BASE >>
""", """		       ((phys_bus_width > 32 ? ROGUE_MIPSFW_REGISTERS_VIRTUAL_BASE :
			 (u32)pvr_dev->regs_resource->start) >>
"""),
    ("""		WARN_ON(phys_bus_width != 36);

""", "")):
    assert s.count(old) == 1, old
    s = s.replace(old, new)
open(sys.argv[1], "w").write(s)
P

# This GPU version (22.40.54.30) has a fault in caching the data of what it draws
# (BRN 61450), and one in the order of memory accesses (BRN 60084). These are the
# settings with which Imagination's own driver avoids them. It goes by what the chip
# says, as the driver has been told another version (gpuid=).
python3 - drivers/gpu/drm/imagination/pvr_fw_startstop.c <<'P'
import sys
s = open(sys.argv[1]).read()
old = """	pvr_cr_write32(pvr_dev, ROGUE_CR_SLC_CTRL_MISC, reg_val);

	return 0;
"""
assert s.count(old) == 1
s = s.replace("#include <linux/", "#include <drm/drm_print.h>\n#include <linux/", 1)
at = s.index("\n", s.rindex("#include")) + 1
s = s[:at] + "\n/* See pvr_vm_create_context() */\nextern bool pvr_te_needs_memory;\nbool pvr_te_needs_memory;\n" + s[at:]
s = s.replace(old, """	u32 revision = pvr_cr_read32(pvr_dev, ROGUE_CR_CORE_REVISION);

	if (pvr_cr_read64(pvr_dev, ROGUE_CR_CORE_ID__PBVNC) == 0x001600280036001eull ||
	    (PVR_CR_FIELD_GET(revision, CORE_REVISION_MAJOR) == 22 &&
	     PVR_CR_FIELD_GET(revision, CORE_REVISION_MINOR) == 40)) {
		u64 bypass = pvr_cr_read64(pvr_dev, ROGUE_CR_SLC_CTRL_BYPASS);

		pvr_cr_write64(pvr_dev, ROGUE_CR_SLC_CTRL_BYPASS, bypass |
			       ROGUE_CR_SLC_CTRL_BYPASS_REQ_IPF_OBJ_EN |
			       ROGUE_CR_SLC_CTRL_BYPASS_REQ_IPF_CPF_EN);
		reg_val |= ROGUE_CR_SLC_CTRL_MISC_ENABLE_PSG_HAZARD_CHECK_EN;
		drm_info_once(from_pvr_device(pvr_dev), "using the workarounds for 22.40.54.30\\n");
		pvr_te_needs_memory = true;
	}

""" + old)
open(sys.argv[1], "w").write(s)
P

# This GPU has the hardware fault that Imagination calls BRN 65273. Its firmware works around
# it, but counts on the memory being laid out in a special way, which the free driver does not
# know: every heap at another place (here), and memory at 0xf800000000 and 0xf900000000 (below).
# Without the first, some geometry jobs end in a fault at 0x65c0000000; without the second, the
# tiling unit never gets ready. The values are from rgxheapconfig_65273.h of Imagination's own
# driver (MIT or GPL-2.0). No other GPU will use this kernel, so replace them for good.
python3 - drivers/gpu/drm/imagination/pvr_rogue_heap_config.h <<'P'
import re, sys
s = open(sys.argv[1]).read()
for heap, base, size in (("GENERAL", "0x65C0000000ull", "SZ_2G"), ("PDSCODEDATA", "0xA800000000ull", "SZ_1G"),
                         ("USCCODE", "0xBA00000000ull", "SZ_1G"), ("TRANSFER_FRAG", "0x0000010000ull", "(SZ_1G - SZ_64K)"),
                         ("VISTEST", "0xE400000000ull", "SZ_2M")):
    for what, value in (("BASE", base), ("SIZE", size)):
        s, n = re.subn(r"(#define ROGUE_%s_HEAP_%s) .*" % (heap, what), r"\1 %s	/* for BRN 65273 */" % value, s)
        assert n == 1, (heap, what)
open(sys.argv[1], "w").write(s)
P
python3 - drivers/gpu/drm/imagination/pvr_vm.c <<'P'
import sys
s = open(sys.argv[1]).read()
at = s.index("struct pvr_vm_context *\npvr_vm_create_context(")
at = s.rindex("/**", 0, at)
s = s[:at] + """extern bool pvr_te_needs_memory;

static int
pvr_vm_map_te_memory(struct pvr_vm_context *vm_ctx)
{
	struct pvr_gem_object *obj = pvr_gem_object_create(vm_ctx->pvr_dev, SZ_1M, 0);
	int err = 0;

	if (IS_ERR(obj))
		return PTR_ERR(obj);
	/* The same memory every 4 GB, up to the end of the address space. */
	for (u64 at = PVR_TE_MEMORY; !err && at < PVR_PAGE_TABLE_ADDR_SPACE_SIZE; at += SZ_4G)
		err = pvr_vm_map(vm_ctx, obj, 0, at, SZ_1M);
	pvr_gem_object_put(obj);	/* the mapping holds it now */
	return err;
}

""" + s[at:]
old = """	kref_init(&vm_ctx->ref_count);

	return vm_ctx;
"""
assert s.count(old) == 1
s = s.replace(old, """	kref_init(&vm_ctx->ref_count);

	if (is_userspace_context && pvr_te_needs_memory) {
		err = pvr_vm_map_te_memory(vm_ctx);
		if (err)
			drm_warn(drm_dev, "no memory for the tiling unit (%d)\\n", err);
	}

	return vm_ctx;
""")
old = """	if (is_user &&
	    !pvr_find_heap_containing("""
assert s.count(old) == 1
s = s.replace(old, """	if (is_user && device_addr < PVR_TE_MEMORY &&
	    !pvr_find_heap_containing(""")
at = s.index("\n", s.rindex("#include")) + 1
s = s[:at] + "\n#define PVR_TE_MEMORY 0xf800000000ull	/* see pvr_vm_map_te_memory() */\n" + s[at:]
open(sys.argv[1], "w").write(s)
P

# Say which part of the GPU caused a fault: the firmware keeps a record of each.
python3 - drivers/gpu/drm/imagination/pvr_dump.c <<'P'
import sys
s = open(sys.argv[1]).read()
at = s.index("/**\n * pvr_dump_context_reset_notification()")
s = s[:at] + """static void
pvr_dump_hwr_info(struct pvr_device *pvr_dev)
{
	struct drm_device *drm_dev = from_pvr_device(pvr_dev);
	struct rogue_fwif_hwrinfobuf *buf;
	static u32 seen;

	buf = pvr_fw_object_vmap(pvr_dev->fw_dev.mem.hwrinfobuf_obj);
	if (IS_ERR(buf))
		return;
	for (u32 i = 0; i < ROGUE_FWIF_HWINFO_MAX; i++) {
		struct rogue_hwrinfo *h = &buf->hwr_info[i];

		if (!h->hwr_number || h->hwr_number <= seen)
			continue;
		drm_info(drm_dev, "fault %u: type %u dm %u event %x flags %x bif_req %llx bif_mmu %llx catalogue %llx",
			 h->hwr_number, h->hwr_type, h->dm, h->event_status, h->hwr_recovery_flags,
			 h->hwr_data.bif_info.bif_req_status, h->hwr_data.bif_info.bif_mmu_status,
			 h->hwr_data.bif_info.pc_address);
	}
	seen = buf->hwr_counter;
	pvr_fw_object_vunmap(pvr_dev->fw_dev.mem.hwrinfobuf_obj);
}

""" + s[at:]
end = s.rindex("\n}")		# the function that reports a reset is the last one
s = s[:end] + "\n\n	pvr_dump_hwr_info(pvr_dev);" + s[end:]
s = s.replace('#include "pvr_dump.h"', '#include "pvr_dump.h"\n#include "pvr_fw.h"', 1)
open(sys.argv[1], "w").write(s)
P

# The speaker's amplifier: on while a program plays, off otherwise, instead of a switch that
# every program would have to know. The switch now says whether it may turn on.
python3 - sound/soc/mediatek/mt8167/mt8167s-es7243.c <<'P'
import sys
s = open(sys.argv[1]).read()
def change(old, new):
    global s
    assert s.count(old) == 1, old
    s = s.replace(old, new)
change("	long ext_spk_amp_en;\n", "	long ext_spk_amp_en;\n	bool playing;\n")
change("	if (priv->ext_spk_amp_en)\n", "	if (priv->ext_spk_amp_en && priv->playing)\n")
change("/* Ext Spk Amp Switch */\nstatic int", """static int mt8167_es7243_spk_prepare(struct snd_pcm_substream *substream)
{
	struct snd_soc_card *card = snd_soc_substream_to_rtd(substream)->card;
	struct mtk_soc_card_data *soc_card_data = snd_soc_card_get_drvdata(card);
	struct mt8167_es7243_priv *priv = soc_card_data->mach_priv;

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		priv->playing = true;
		if (priv->ext_spk_amp_en)
			mt8167_es7243_ext_spk_amp_turn_on(card);
	}
	return 0;
}

static int mt8167_es7243_spk_hw_free(struct snd_pcm_substream *substream)
{
	struct snd_soc_card *card = snd_soc_substream_to_rtd(substream)->card;
	struct mtk_soc_card_data *soc_card_data = snd_soc_card_get_drvdata(card);
	struct mt8167_es7243_priv *priv = soc_card_data->mach_priv;

	if (substream->stream == SNDRV_PCM_STREAM_PLAYBACK) {
		priv->playing = false;
		mt8167_es7243_ext_spk_amp_turn_off(card);
	}
	return 0;
}

static const struct snd_soc_ops mt8167_es7243_spk_ops = {
	.prepare = mt8167_es7243_spk_prepare,
	.hw_free = mt8167_es7243_spk_hw_free,
};

/* Ext Spk Amp Switch */
static int""")
change("		.id = DAI_LINK_INT_ADDA,\n", "		.id = DAI_LINK_INT_ADDA,\n		.ops = &mt8167_es7243_spk_ops,\n")
open(sys.argv[1], "w").write(s)
P

# For the GPU (see gpu/README.md); by leow149, GPL-2.0:
# https://github.com/leow149/trimui-a133-mainline-port
git apply "$here"/patches/*.patch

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
