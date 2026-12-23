#!/usr/bin/env python3
"""Make initramfs archives (cpio "newc").

  cpio.py rootfs.tar.gz out.cpio      convert a root filesystem tarball
"""
import posixpath
import stat
import sys
import tarfile


class Cpio:
    def __init__(self):
        self.out, self.ino = bytearray(), 1

    def add(self, name, mode, data=b"", dev=(0, 0)):
        raw = name.encode() + b"\0"
        fields = (self.ino, mode, 0, 0, 1, 0, len(data), 0, 0, *dev, len(raw), 0)
        self.ino += 1
        self.out += b"070701" + b"".join(b"%08X" % f for f in fields) + raw
        self.out += b"\0" * (-len(self.out) % 4) + data
        self.out += b"\0" * (-len(self.out) % 4)

    def finish(self):
        self.add("TRAILER!!!", 0)
        self.out += b"\0" * (-len(self.out) % 512)
        return bytes(self.out)


def from_tar(path):
    c, files = Cpio(), {}
    with tarfile.open(path) as tar:
        for m in tar:
            name = posixpath.normpath(m.name)
            if name == ".":
                continue
            if m.isdir():
                c.add(name, stat.S_IFDIR | m.mode)
            elif m.issym():
                c.add(name, stat.S_IFLNK | 0o777, m.linkname.encode())
            elif m.isreg():
                files[name] = tar.extractfile(m).read()
                c.add(name, stat.S_IFREG | m.mode, files[name])
            elif m.islnk():                     # hard link: store a second copy
                c.add(name, stat.S_IFREG | m.mode, files[posixpath.normpath(m.linkname)])
    return c.finish()


if __name__ == "__main__":
    with open(sys.argv[2], "wb") as f:
        f.write(from_tar(sys.argv[1]))
