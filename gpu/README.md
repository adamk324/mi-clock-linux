# The GPU: an experiment

The clock has a PowerVR Rogue GE8300, version 22.40.54.30. On 2026-12-24 its own
processor started for the first time under Linux and did 200 of 200 small jobs
(`gpucheck.c`), also after sleeping. The same day it drew its first pictures in memory, with
Mesa's Vulkan driver (`first.c`): a plain colour, and this triangle, 50 times in a row with
the same result to the last pixel. Nothing it draws reaches the screen yet.

![The first triangle](triangle.png)

- Imagination has published no firmware for this version. The one for 22.67.54.30 runs:
  `rogue_22.67.54.30_v1.fw` from https://gitlab.freedesktop.org/imagination/linux-firmware
  (branch `powervr`), in `/lib/firmware/powervr`.
- `kernel/build.sh` lets the free driver start the GPU's processor on a 32-bit bus.
- While this version sets up its tiling unit, it writes to 0xf800000000, 0xf900000000 and so
  on, and hangs if there is no memory. `kernel/build.sh` gives every GPU address space 1 MB
  there, the same at all eight steps up to the end. (Found by experiment. What the unit
  writes there is not known.)
- `build.sh` builds Mesa with the GE8300 patches of
  https://github.com/leow149/trimui-a133-mainline-port.
- `kernel/dts/clock-gpu.dts` describes the GPU. No image uses it: start it with `kexec`
  from the running system, so that an ordinary restart brings the usual clock back.

      modprobe powervr exp_hw_support=1 gpuid=22.67.54.30

Still missing: a way for its pictures onto the screen, which has no DRM driver here, and
tests with anything bigger than a triangle.
