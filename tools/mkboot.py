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
LIMIT = 0x50000000              # below the Wi-Fi chip's memory at 0x54200000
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


def system(kernel_dir):
    """Our own files, unpacked over Alpine's: the same for every clock."""
    c = Cpio()
    c.add("dev", stat.S_IFDIR | 0o755)
    c.add("dev/console", stat.S_IFCHR | 0o600, dev=(5, 1))
    for name in ("init", "wifi-scan", "wifi-connect", "clock-update", "clock-disk", "clock-sound", "clock-bluetooth", "clock-desktop", "clock-browser", "clock-firmware", "packages", "packages-disk"):
        c.add(name, stat.S_IFREG | 0o755, read(ROOT, "rootfs", name).replace(b"\r\n", b"\n"))
    for name in ("clock-ui", "clock-pad", "clock-remote", "clock-wifi", "clock-bt", "clock-boot", "clock-super"):
        c.add(name, stat.S_IFREG | 0o755, read(kernel_dir, name))
    c.add("version", stat.S_IFREG | 0o644, read(kernel_dir, "version"))
    return c.finish()


def personal(firmware=None, timezone="UTC0"):
    """What belongs to one clock."""
    c = Cpio()
    c.add("timezone", stat.S_IFREG | 0o644, timezone.encode() + b"\n")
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


def build_blob(shim, image, initrd, tree, cmdline):
    if image[0x38:0x3C] != b"ARM\x64":
        raise SystemExit("not an arm64 Linux Image")
    image_size, = struct.unpack_from("<Q", image, 16)       # includes .bss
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
    dtbo_size, dtbo_at = struct.unpack_from("<IQ", stock, 1632)
    dtb_size, = struct.unpack_from("<I", stock, 1648)
    at = page + sum(align(n, page) for n in (ksize, rsize, ssize))
    dtbo = stock[at:at + dtbo_size]                 # only recovery images have one
    at += align(dtbo_size, page)
    dtb = stock[at:at + dtb_size]
    # Linux finds its initramfs in the payload. LK only wants to see some ramdisk
    # when it starts an image from storage; it stops with an assertion without one.
    ramdisk = gzip.compress(Cpio().finish(), mtime=0).ljust(page, b"\0")

    sha = hashlib.sha1()
    for part in (payload, ramdisk, b"", dtbo, dtb):         # kernel, ramdisk, second, dtbo, dtb
        sha.update(part + struct.pack("<I", len(part)))
    head = struct.pack("<8s10I", magic, len(payload), BLOB, len(ramdisk), raddr, 0, saddr,
                       tags, page, 2, osver)
    head += bytes(16) + b"bootopt=64S3,32N2,64N2".ljust(512, b"\0")   # last 64: AArch64
    head += sha.digest().ljust(32, b"\0") + bytes(1024)
    dtbo_at = page + align(len(payload), page) + len(ramdisk) if dtbo else 0
    head += struct.pack("<IQIIQ", dtbo_size, dtbo_at, 1660, len(dtb), tags)
    return b"".join(p + bytes(-len(p) % page) for p in (head, payload, ramdisk, dtbo, dtb))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--stock", required=True, help="your clock's own boot.img, or recovery.img to make an image for that partition")
    ap.add_argument("--kernel-dir", default=os.path.join(ROOT, "out", "kernel"))
    ap.add_argument("--dtb", default="clock-min.dtb")
    ap.add_argument("--append", default="", help="more kernel command line")
    ap.add_argument("--firmware", help="folder with your clock's own Wi-Fi firmware files")
    ap.add_argument("--timezone", default="UTC0",
                    help="POSIX time zone, for example CET-1CEST,M3.5.0,M10.5.0/3")
    ap.add_argument("--zstd", action="store_true", help="pack the system tighter, to write it to a partition")
    ap.add_argument("--payload", help="use a finished recovery.gz or boot.gz of a release; only --stock and --out matter then")
    ap.add_argument("--out", required=True)
    a = ap.parse_args()

    if a.payload:
        img = boot_image(read(a.payload), read(a.stock))
        with open(a.out, "wb") as f:
            f.write(img)
        print(f"{a.out}: {len(img)} bytes")
        return
    initrd = (read(a.kernel_dir, "rootfs.cpio") + read(a.kernel_dir, "modules.cpio") +
              system(a.kernel_dir) + personal(a.firmware, a.timezone))
    if a.zstd:                  # small enough for the boot and recovery partitions
        import zstandard
        initrd = zstandard.ZstdCompressor(19).compress(initrd)
    blob, layout = build_blob(
        read(a.kernel_dir, "shim.bin"), read(a.kernel_dir, "Image"), initrd,
        fdt.parse(read(a.kernel_dir, a.dtb)), f"{CMDLINE} {a.append}".strip())
    img = boot_image(gzip.compress(blob, 9, mtime=0), read(a.stock))
    with open(a.out, "wb") as f:
        f.write(img)
    print(", ".join(f"{k} {v:#x}" for k, v in layout.items()))
    print(f"{a.out}: {len(img)} bytes")


if __name__ == "__main__":
    main()
