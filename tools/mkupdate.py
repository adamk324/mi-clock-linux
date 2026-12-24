#!/usr/bin/env python3
"""Pack out/kernel as one update file for the clock (rootfs/clock-update installs it).

    tools/mkupdate.py out/kernel/clock-update.tar.gz

It has everything but what belongs to one clock: Wi-Fi firmware, calibration, time
zone and login stay on the clock and are added there.
"""
import gzip
import hashlib
import io
import os
import subprocess
import sys
import tarfile

import fdt
from mkboot import CMDLINE, ROOT, build_blob, read, system

kdir = os.path.join(ROOT, "out", "kernel")
files = {
    "Image": read(kdir, "Image"),
    "clock.dtb": read(kdir, "clock-gpu.dtb"),
    "initramfs.cpio": read(kdir, "rootfs.cpio") + read(kdir, "modules.cpio") + system(kdir),
    "cmdline": CMDLINE.encode() + b"\n",
    "version": read(kdir, "version"),
}
# For the boot partition: the shim, Linux and its system in one piece. The system is
# packed twice, because gzip alone, which LK needs, does not get it under 16 MiB.
packed = subprocess.run(["zstd", "-19", "-q", "-c"], input=files["initramfs.cpio"],
                        stdout=subprocess.PIPE, check=True).stdout
blob, _ = build_blob(read(kdir, "shim.bin"), files["Image"], packed, fdt.parse(files["clock.dtb"]), CMDLINE)
files["boot.gz"] = gzip.compress(blob, 9, mtime=0)
print("boot.gz:", len(files["boot.gz"]), "bytes")
if len(files["boot.gz"]) > 16 * 2**20 - 128 * 1024:
    raise SystemExit("boot.gz does not fit into the boot partition")
# The same for the recovery partition (recovery/): it stays in memory, whatever is installed.
blob, _ = build_blob(read(kdir, "shim.bin"), files["Image"], packed, fdt.parse(files["clock.dtb"]),
                     CMDLINE + " no-disk from-recovery")
with open(os.path.join(kdir, "recovery.gz"), "wb") as f:
    f.write(gzip.compress(blob, 9, mtime=0))
files["SHA256SUMS"] = "".join(f"{hashlib.sha256(d).hexdigest()}  {n}\n" for n, d in files.items()).encode()

buf = io.BytesIO()
with tarfile.open(fileobj=buf, mode="w") as tar:
    for name, data in files.items():
        info = tarfile.TarInfo(name)
        info.size = len(data)
        tar.addfile(info, io.BytesIO(data))
with open(sys.argv[1], "wb") as f:
    f.write(gzip.compress(buf.getvalue(), 9, mtime=0))
with open(sys.argv[1], "rb") as f, open(sys.argv[1] + ".sha256", "w", newline="\n") as out:
    out.write(f"{hashlib.sha256(f.read()).hexdigest()}  {os.path.basename(sys.argv[1])}\n")
print(sys.argv[1], os.path.getsize(sys.argv[1]), "bytes, build", files["version"].decode().strip())
