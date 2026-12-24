#!/usr/bin/env python3
"""Build a boot image that starts Linux on the Mi Smart Clock from RAM.

LK unpacks one gzip'd blob to 0x40080000 and jumps to it:

    0x40080000  boot/shim.S
    0x40200000  Linux Image
                initramfs: Alpine + rootfs/init
                device tree, with the initramfs address and command line added

The boot image header and its device tree section are copied from your own stock
boot.img, because LK checks them; Linux never sees that device tree.

    python tools/mkboot.py --stock boot.bin --dtb clock-min.dtb --out out/clock-1cpu.img \\
        --append nr_cpus=1
    fastboot boot out/clock-1cpu.img        (writes nothing to the clock)
"""
import argparse
import gzip
import hashlib
import os
import stat
import struct

import fdt
from cpio import Cpio

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
BLOB, KERNEL = 0x40080000, 0x40200000
LIMIT = 0x43000000              # far below the firmware's memory at 0x54400000
CMDLINE = ("earlycon=clockfb keep_bootcon console=tty0 fbcon=rotate:3 "
           "consoleblank=0 loglevel=7 panic=0 clk_ignore_unused "
           "regulator_ignore_unused")


def read(*path):
    with open(os.path.join(*path), "rb") as f:
        return f.read()


def align(n, a):
    return (n + a - 1) & ~(a - 1)


# Names under /lib/firmware that the Wi-Fi driver asks for, and the files they are.
FIRMWARE = {
    "ROMv2_lm_patch_1_0_hdr.bin": "ROMv2_lm_patch_1_0_hdr.bin",
    "ROMv2_lm_patch_1_1_hdr.bin": "ROMv2_lm_patch_1_1_hdr.bin",
    "WMT_SOC.cfg": "WMT_SOC.cfg",
    "WIFI_RAM_CODE_8167": "WIFI_RAM_CODE_8167",
    "data/nvram/APCFG/APRDEB/WIFI": "WIFI_NVRAM",
}


def overlay(ui=None, wifi=None, firmware=None, timezone="UTC0"):
    """Our own files, unpacked over Alpine's."""
    c = Cpio()
    c.add("dev", stat.S_IFDIR | 0o755)
    c.add("dev/console", stat.S_IFCHR | 0o600, dev=(5, 1))
    c.add("init", stat.S_IFREG | 0o755, read(ROOT, "rootfs", "init").replace(b"\r\n", b"\n"))
    for name in ("wifi-scan", "wifi-connect"):
        c.add(name, stat.S_IFREG | 0o755, read(ROOT, "rootfs", name).replace(b"\r\n", b"\n"))
    c.add("timezone", stat.S_IFREG | 0o644, timezone.encode() + b"\n")
    if ui:
        c.add("clock-ui", stat.S_IFREG | 0o755, ui)
    if wifi:
        c.add("clock-wifi", stat.S_IFREG | 0o755, wifi)
    if firmware:
        made = set()
        for name, file in FIRMWARE.items():
            path = "lib/firmware/" + name
            for i, ch in enumerate(path):
                if ch == "/" and path[:i] not in made | {"lib"}:
                    made.add(path[:i])
                    c.add(path[:i], stat.S_IFDIR | 0o755)
            c.add(path, stat.S_IFREG | 0o600, read(firmware, file))
    return c.finish()


def build_blob(shim, image, rootfs, tree, cmdline, **files):
    if image[0x38:0x3C] != b"ARM\x64":
        raise SystemExit("not an arm64 Linux Image")
    image_size, = struct.unpack_from("<Q", image, 16)       # includes .bss
    initrd = rootfs + overlay(**files)
    initrd_at = align(KERNEL + max(image_size, len(image)), 0x200000)
    dtb_at = align(initrd_at + len(initrd), 0x200000)

    chosen = tree.child("chosen", create=True)
    chosen.props["bootargs"] = cmdline.encode() + b"\0"
    chosen.props["linux,initrd-start"] = struct.pack(">Q", initrd_at)
    chosen.props["linux,initrd-end"] = struct.pack(">Q", initrd_at + len(initrd))
    dtb = fdt.build(tree)
    end = align(dtb_at + len(dtb), 64)
    if end > LIMIT:
        raise SystemExit(f"too big: ends at {end:#x}, limit {LIMIT:#x}")

    blob = bytearray(end - BLOB)
    blob[:len(shim)] = shim
    struct.pack_into("<3Q", blob, len(shim) - 24, dtb_at, KERNEL, end)
    for at, data in ((KERNEL, image), (initrd_at, initrd), (dtb_at, dtb)):
        blob[at - BLOB:at - BLOB + len(data)] = data
    return bytes(blob), dict(kernel=KERNEL, initramfs=initrd_at, dtb=dtb_at, end=end)


def boot_image(payload, stock):
    f = struct.unpack_from("<8s10I", stock)
    magic, ksize, _, rsize, raddr, ssize, saddr, tags, page, version, osver = f
    if magic != b"ANDROID!" or version != 2:
        raise SystemExit("the stock boot.img must be an Android boot image, version 2")
    dtbo_size, = struct.unpack_from("<I", stock, 1632)
    dtb_size, = struct.unpack_from("<I", stock, 1648)
    at = page + sum(align(n, page) for n in (ksize, rsize, ssize, dtbo_size))
    dtb = stock[at:at + dtb_size]

    sha = hashlib.sha1()
    for part in (payload, b"", b"", b"", dtb):      # kernel, ramdisk, second, dtbo, dtb
        sha.update(part + struct.pack("<I", len(part)))
    head = struct.pack("<8s10I", magic, len(payload), BLOB, 0, raddr, 0, saddr,
                       tags, page, 2, osver)
    head += bytes(16) + b"bootopt=64S3,32N2,64N2".ljust(512, b"\0")   # last 64: AArch64
    head += sha.digest().ljust(32, b"\0") + bytes(1024)
    head += struct.pack("<IQIIQ", 0, 0, 1660, len(dtb), tags)
    return b"".join(p + bytes(-len(p) % page) for p in (head, payload, dtb))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--stock", required=True, help="your clock's own boot.img")
    ap.add_argument("--kernel-dir", default=os.path.join(ROOT, "out", "kernel"))
    ap.add_argument("--dtb", default="clock-min.dtb")
    ap.add_argument("--append", default="", help="more kernel command line")
    ap.add_argument("--firmware", help="folder with your clock's own Wi-Fi firmware files")
    ap.add_argument("--timezone", default="UTC0",
                    help="POSIX time zone, for example CET-1CEST,M3.5.0,M10.5.0/3")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    blob, layout = build_blob(
        read(ROOT, "out", "shim.bin"), read(a.kernel_dir, "Image"),
        read(a.kernel_dir, "rootfs.cpio") + read(a.kernel_dir, "modules.cpio"), fdt.parse(read(a.kernel_dir, a.dtb)),
        f"{CMDLINE} {a.append}".strip(),
        ui=read(a.kernel_dir, "clock-ui"),
        wifi=read(a.kernel_dir, "clock-wifi"), firmware=a.firmware, timezone=a.timezone)
    img = boot_image(gzip.compress(blob, 9, mtime=0), read(a.stock))
    with open(a.out, "wb") as f:
        f.write(img)
    print(", ".join(f"{k} {v:#x}" for k, v in layout.items()))
    print(f"{a.out}: {len(img)} bytes")


if __name__ == "__main__":
    main()
