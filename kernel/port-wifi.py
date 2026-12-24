#!/usr/bin/env python3
"""Adapt MediaTek's Wi-Fi driver, as ported in the x04g-7.4-consys branch, to the
final Linux 7.4 interfaces.   kernel/port-wifi.py <kernel source folder>

In 7.4 several cfg80211 operations take a wireless_dev instead of a net_device,
keys have a type instead of a "pairwise" flag, and cfg80211 chooses the cookies
of off-channel requests. Small adapters convert the arguments, so the driver's
own functions stay as they are.
"""
import os
import re
import sys

BASE = os.path.join(sys.argv[1], "drivers", "misc", "mediatek")
GEN2 = "connectivity/wlan/gen2/os/linux/"


def edit(path, *changes):
    path = os.path.join(BASE, path)
    with open(path, encoding="utf-8", errors="surrogateescape", newline="") as f:
        text = f.read()
    for old, new, count in changes:
        if text.count(old) != count:
            raise SystemExit(f"{path}: found {text.count(old)} times, expected {count}: {old!r}")
        text = text.replace(old, new)
    with open(path, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
        f.write(text)


ADAPTERS = {
    "add_key": ("int link_id, u8 idx, enum nl80211_key_type type, const u8 *mac, struct key_params *params",
                "link_id, idx, type == NL80211_KEYTYPE_PAIRWISE, mac, params"),
    "get_key": ("int link_id, u8 idx, enum nl80211_key_type type, const u8 *mac, void *cookie, "
                "void (*callback)(void *cookie, struct key_params *)",
                "link_id, idx, type == NL80211_KEYTYPE_PAIRWISE, mac, cookie, callback"),
    "del_key": ("int link_id, u8 idx, enum nl80211_key_type type, const u8 *mac",
                "link_id, idx, type == NL80211_KEYTYPE_PAIRWISE, mac"),
    "set_default_mgmt_key": ("int link_id, u8 idx", "link_id, idx"),
    "get_station": ("const u8 *mac, struct station_info *info", "mac, info"),
    "change_station": ("const u8 *mac, struct station_parameters *params", "mac, params"),
    "add_station": ("const u8 *mac, struct station_parameters *params", "mac, params"),
    "del_station": ("struct station_del_parameters *params", "params"),
}
COOKIE = {
    "remain_on_channel": ("struct ieee80211_channel *chan, unsigned int duration, u64 cookie, const u8 *rx_addr",
                          "chan, duration, &cookie"),
    "mgmt_tx": ("struct cfg80211_mgmt_tx_params *params, u64 cookie", "params, &cookie"),
}


def adapters(prefix, names):
    out = ["\n/* Linux 7.4 passes other arguments than the functions below expect. */"]
    for name in names:
        table, dev = (ADAPTERS, "wdev->netdev") if name in ADAPTERS else (COOKIE, "wdev")
        params, args = table[name]
        out.append(f"static int {prefix}{name}_74(struct wiphy *wiphy, struct wireless_dev *wdev,\n"
                   f"\t\t{params})\n{{\n\treturn {prefix}{name}(wiphy, {dev}, {args});\n}}\n")
    return "\n".join(out) + "\n"


def use_adapters(path, ops, prefix, names, extra):
    edit(path, (ops, adapters(prefix, names) + ops, 1),
         *((f"\t.{n} = {prefix}{n},", f"\t.{n} = {prefix}{n}_74,", 1) for n in names), extra)


# Private ioctls: Linux dropped this hook, and only MediaTek's own tools use them.
use_adapters(GEN2 + "gl_init.c", "static struct cfg80211_ops mtk_wlan_ops = {", "mtk_cfg80211_",
             [*ADAPTERS, *COOKIE], ("\t.ndo_do_ioctl = wlanDoIOCTL,\n", "", 1))
use_adapters(GEN2 + "gl_p2p.c", "static struct cfg80211_ops mtk_p2p_ops = {", "mtk_p2p_cfg80211_",
             ["add_key", "get_key", "del_key", "get_station", "del_station", *COOKIE],
             ("\t.ndo_do_ioctl = p2pDoIOCTL,\n", "", 1))

# Use the cookie we are given; the driver used to make its own.
edit(GEN2 + "gl_cfg80211.c", ("\t\t*cookie = prGlueInfo->u8Cookie++;\n", "", 2))
edit(GEN2 + "gl_p2p_cfg80211.c", ("\t\t*cookie = prGlueP2pInfo->u8Cookie++;\n", "", 2))
edit(GEN2 + "gl_p2p_kal.c", *((f"cfg80211_{n}_sta(prGlueInfo->prP2PInfo->prDevHandler,",
                               f"cfg80211_{n}_sta(prGlueInfo->prP2PInfo->prDevHandler->ieee80211_ptr,", 1)
                              for n in ("new", "del")))

edit("connectivity/common/common_detect/wmt_gpio.h", ("#include <linux/of_gpio.h>\n", "", 1))
# Pins of separate Wi-Fi chips. The clock's is inside the processor and has none.
edit("connectivity/common/common_detect/wmt_gpio.c",
     ("of_get_named_gpio(node,\n\t\t\t\t\tgpio_pin_name[i], 0);", "-1;", 1))

# Writes of any length to these debug files could go past the end of the buffer.
edit(GEN2 + "gl_proc.c", *((f"\tif ({cond})\n\t\tu4CopySize = count;",
                            "\tu4CopySize = min_t(size_t, count, u4CopySize - 1);", n)
                           for cond, n in (("u4CopySize >= count + 1", 2), ("u4CopySize >= count+1", 1),
                                           ("u4CopySize >= (count + 1)", 1))))

# "Elian" takes Wi-Fi passwords from a phone app over the air and logs them.
edit("connectivity/wlan/gen2/Makefile", ("HAS_CONFIG_ELIAN_SUPPORT=y", "HAS_CONFIG_ELIAN_SUPPORT=n", 1))

# strncpy() is gone from the kernel. The driver relies on its exact behaviour.
with open(os.path.join(BASE, "include", "port-7.4.h"), "w", newline="\n") as f:
    f.write("""/* SPDX-License-Identifier: GPL-2.0 */
#ifndef PORT_7_4_H
#define PORT_7_4_H
#ifndef __ASSEMBLY__
#include <linux/string.h>
static inline char *mtk_strncpy(char *dst, const char *src, size_t n)
{
	size_t i = 0;

	for (; i < n && src[i]; i++)
		dst[i] = src[i];
	for (; i < n; i++)
		dst[i] = 0;
	return dst;
}
#define strncpy mtk_strncpy
#endif
#endif
""")
with open(os.path.join(BASE, "Makefile"), encoding="utf-8", newline="") as f:
    makefile = f.read()
with open(os.path.join(BASE, "Makefile"), "w", encoding="utf-8", newline="") as f:
    f.write("subdir-ccflags-y += -include $(srctree)/drivers/misc/mediatek/include/port-7.4.h\n" + makefile)
print("Wi-Fi driver adapted")

# "Bluetooth over Wi-Fi" takes the device number of graphics cards (226), and then
# Linux's own graphics cannot start. Give it one that is free for local use.
edit(GEN2 + "gl_bow.c", ("MKDEV(226, 0)", "MKDEV(240, 0)", 1))
