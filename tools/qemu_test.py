#!/usr/bin/env python3
"""Boot the clock's kernel in QEMU with the clock's memory layout, and save what
the clock's screen would show, turned upright.

QEMU's virt board has other addresses for the interrupt controller and no
MediaTek hardware, so this uses QEMU's own device tree with the clock's RAM size
and framebuffer added. It tests everything except the clock's drivers.

    python tools/qemu_test.py --out out/qemu.png [--append nr_cpus=1] [--seconds 25]
"""
import argparse
import json
import os
import socket
import stat
import struct
import subprocess
import tempfile
import time
import zlib

import fdt
from cpio import Cpio
from mkboot import BLOB, CMDLINE, KERNEL, ROOT, build_blob, personal, read, system

QEMU = os.environ.get("QEMU", r"C:\Program Files\qemu\qemu-system-aarch64.exe"
                      if os.name == "nt" else "qemu-system-aarch64")
FB, W, H = 0x7F2C0000, 480, 800
SHIM = 0x40100000


def machine(extra="", smp=4):
    return [QEMU, "-M", "virt,virtualization=on,gic-version=2,highmem=off" + extra,
            "-cpu", "cortex-a35", "-smp", str(smp), "-m", "1G", "-nic", "none",
            "-display", "none"]


def qmp(port, name, **args):
    with socket.create_connection(("127.0.0.1", port), timeout=15) as s:
        f = s.makefile("rw")
        f.readline()
        for cmd, a in (("qmp_capabilities", {}), (name, args)):
            f.write(json.dumps({"execute": cmd, "arguments": a}) + "\n")
            f.flush()
            while True:
                r = json.loads(f.readline())
                if "error" in r:
                    raise SystemExit(r["error"]["desc"])
                if "return" in r:
                    break


def save_png(path, fb):
    """Turn the 480x800 framebuffer upright (800x480). Pixels without full alpha
    are drawn dark red: the clock would not show them properly."""
    px = struct.unpack(f"<{W * H}I", fb)
    rows = bytearray()
    for y in range(W):
        rows.append(0)
        for x in range(H):
            p = px[(H - 1 - x) * W + y]
            rows += (p & 0xFFFFFF).to_bytes(3, "big") if p >> 24 == 0xFF else b"\x60\0\0"

    def chunk(kind, d):
        return struct.pack(">I", len(d)) + kind + d + struct.pack(">I", zlib.crc32(kind + d))
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">2I5B", H, W, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(bytes(rows))) + chunk(b"IEND", b""))
    return sum(p >> 24 != 0xFF for p in px)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--append", default="")
    ap.add_argument("--update", help="update file to put in the system as /update.tar.gz")
    ap.add_argument("--seconds", type=float, default=25)
    ap.add_argument("--port", type=int, default=4455)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    kdir = os.path.join(ROOT, "out", "kernel")

    with tempfile.TemporaryDirectory() as tmp:
        p = lambda n: os.path.join(tmp, n).replace("\\", "/")
        subprocess.run(machine(f",dumpdtb={p('virt.dtb')}"), check=True, capture_output=True)
        tree = fdt.parse(read(p("virt.dtb")))
        clock = fdt.parse(read(kdir, "clock-min.dtb"))
        tree.child("memory@40000000").props["reg"] = clock.child("memory@40000000").props["reg"]
        tree.children.append(clock.child("reserved-memory"))
        chosen = tree.child("chosen")
        cells = {"#address-cells": struct.pack(">I", 2), "#size-cells": struct.pack(">I", 2)}
        chosen.props.update(cells, ranges=b"")
        # kexec refuses a kaslr-seed; the clock's device tree has none.
        for name in ("stdout-path", "kaslr-seed", "rng-seed"):
            chosen.props.pop(name, None)
        chosen.children.append(clock.child("chosen").child("framebuffer@7f2c0000"))

        initrd = read(kdir, "rootfs.cpio") + read(kdir, "modules.cpio") + system(kdir) + personal()
        if a.update:
            c = Cpio()
            c.add("update.tar.gz", stat.S_IFREG | 0o644, read(a.update))
            initrd += c.finish()
        cmdline = f"{CMDLINE} {a.append}".replace("console=tty0", "console=ttyAMA0 console=tty0")
        blob, _ = build_blob(read(ROOT, "out", "shim-qemu.bin"), read(kdir, "Image"), initrd, tree, cmdline)
        # QEMU keeps its own device tree in the first MiB, so the shim goes after it.
        with open(p("shim"), "wb") as f:
            f.write(blob[:4096])
        with open(p("linux"), "wb") as f:
            f.write(blob[KERNEL - BLOB:])
        log = os.path.splitext(a.out)[0] + ".log"
        q = subprocess.Popen(machine() + [
            "-serial", f"file:{log}", "-no-reboot",
            "-device", f"loader,file={p('shim')},addr={SHIM:#x},force-raw=on",
            "-device", f"loader,file={p('linux')},addr={KERNEL:#x},force-raw=on",
            "-device", f"loader,addr={SHIM:#x},cpu-num=0",
            "-qmp", f"tcp:127.0.0.1:{a.port},server,nowait"])
        try:
            time.sleep(a.seconds)
            qmp(a.port, "pmemsave", val=FB, size=W * H * 4, filename=p("fb"))
            faint = save_png(a.out, read(p("fb")))
        finally:
            q.kill()
            q.wait()
    print(f"{a.out}: {faint} pixels without full alpha; serial log in {log}")


if __name__ == "__main__":
    main()
