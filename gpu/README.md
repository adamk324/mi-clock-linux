# The GPU: an experiment

The clock has a PowerVR Rogue GE8300, version 22.40.54.30. On 2026-12-24 its own
processor started for the first time under Linux and did 200 of 200 small jobs
(`gpucheck.c`), also after sleeping. Nothing has been drawn with it yet.

- Imagination has published no firmware for this version. The one for 22.67.54.30 runs:
  `rogue_22.67.54.30_v1.fw` from https://gitlab.freedesktop.org/imagination/linux-firmware
  (branch `powervr`), in `/lib/firmware/powervr`.
- `kernel/build.sh` lets the free driver start the GPU's processor on a 32-bit bus.
- `kernel/dts/clock-gpu.dts` describes the GPU. No image uses it: start it with `kexec`
  from the running system, so that an ordinary restart brings the usual clock back.

      modprobe powervr exp_hw_support=1 gpuid=22.67.54.30

Still missing: Mesa for this version (it lists its close relatives as unsupported), and a
way for its pictures onto the screen, which has no DRM driver here.
