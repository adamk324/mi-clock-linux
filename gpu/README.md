# The GPU

The clock has a PowerVR Rogue GE8300, version 22.40.54.30. On 2026-12-24 its own
processor started for the first time under Linux and did 200 of 200 small jobs
(`gpucheck.c`), also after sleeping. The same day it drew its first pictures in memory, with
Mesa's Vulkan driver (`first.c`): a plain colour, and this triangle, 50 times in a row with
the same result to the last pixel.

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
- `kernel/dts/clock-gpu.dts` describes the GPU and the display. Nothing loads their drivers
  at the start; `/clock-desktop` does for "LXQt (GPU)".

      modprobe powervr exp_hw_support=1 gpuid=22.67.54.30

## OpenGL

Alpine's own Mesa (25.1.9) runs OpenGL ES on top of the Vulkan driver, through Zink. `gl.c`
draws four scenes of 800x480 in memory; `gl.sh cpu|gpu` picks who does it. Measured on the
clock on 2026-12-24, waiting for each picture to be finished:

| Scene | Processor (4 cores) | GPU | Processor time per picture, processor / GPU |
|---|---|---|---|
| Clear | 1486 a second | 393 a second | 1.6 / 0.8 ms |
| Triangle | 359 | 362 | 9.4 / 0.9 ms |
| One full picture | 81 | 211 | 47 / 0.9 ms |
| Eight half see-through windows | 25 | 65 | 152 / 1.2 ms |

Twelve runs in a row gave the same picture and no GPU errors. Zink warns that the driver
lacks `fillModeNonSolid` (drawing outlines only).

## On the screen

`kernel/clockdrm.c` is a small display driver (KMS). It leaves the panel as the bootloader
started it, and only tells the display chip which picture to show, between two pictures. The
GPU draws straight into that memory. `kernel/dts/clock-gpu.dts` has it too.

`show.c` tries it: `show plain` for a test picture, `showgl.sh cpu|gpu` for moving graphics
(a turning triangle under six see-through windows). Measured on 2026-12-24, 480x800:

| | Shown a second | Time to draw one | Processor time for one |
|---|---|---|---|
| GPU | 55.3, all the panel can show | 9.2 ms | 1.8 ms |
| Processor (4 cores) | 44.1 | 16.7 ms | 49 ms |

The GPU is small. The same scene took it 28.5 ms while its colours were calculated for every
pixel instead of every corner.

## The desktop

"LXQt (GPU)" in the clock's desktop list: LXQt's panel and programs run under labwc (Wayland),
which puts the windows together with OpenGL and turns the picture for the panel.
`rootfs/clock-desktop` starts it, and installs its parts: Alpine's packages, the GPU's firmware
from Imagination, and `clock-gpu.tar.gz`, which `gpu.yml` builds and publishes as `gpu-<n>`:
Mesa's driver, and `gbm-display.c`. The display chip needs a picture in one unbroken piece of
memory, which the GPU's driver does not give, so labwc gets it from the display driver.

- The clock's face comes back when labwc ends. The drivers stay loaded; idle, they take about
  2 MB, and the GPU sleeps. It needs a nudge for that: the driver tries only once, too early.
- labwc's Vulkan drawing (`WLR_RENDERER=vulkan`) looks fast, but causes GPU faults whenever a
  window moves. OpenGL causes none.
- Moving a 600x400 window: 52 pictures a second (the panel shows 55.6). With a full-screen
  picture as the background, `/root/background.jpg` or `.png`: 27.5. The GPU is at its limit.
- SuperTuxKart runs on it, about 8 pictures a second in a race with simple settings. With
  its normal textures it runs out of memory: set them to low, 256 pixels at most.
- Not there: the panel's tray (X11 only) and icons on the background.
