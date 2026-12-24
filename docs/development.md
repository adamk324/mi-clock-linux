# How Linux came to the clock

## Approach

It starts from what an earlier project,
[x04g-ios12](https://github.com/adamk324/x04g-ios12), measured on a real clock
while booting another kernel there:

- LK, the bootloader, unpacks and starts a 64-bit image with `fastboot boot`.
- The framebuffer is at `0x7f2c0000`, 480x800, and needs opaque pixels.
- One CPU core, its timer and the interrupt controller work.
- LK's watchdog must be stopped, and LK's own text erased.

So the first image describes only that hardware to Linux. More is added one step
at a time, and the log is on the clock's screen from the first moment:

| Image | Adds | Command line |
|---|---|---|
| 1 | nothing: the hardware above | `clock-min.dtb`, `nr_cpus=1` |
| 2 | the other three CPU cores | `clock-min.dtb` |
| 3 | a shell on the USB port | `clock-usb.dtb` |
| 4 | the touch panel, as `/dev/input/event0` | `clock-touch.dtb` |
| 5 | backlight, real-time clock and the touch interface (`ui/`) | `clock-ui.dtb` |
| 6 | Wi-Fi | `clock-wifi.dtb` |

Until you tap **Install**, every partition is locked against writing, so the clock's
Android stays as it is. Reading was checked first: 21 of 25
partitions matched a backup, among them the 1.5 GB `super`.
Add `--append checks` to `mkboot.py` to test the timer, memory and cores and to
load the drivers one by one, and `--append memtest=4` to have the kernel test its
RAM at start-up. Graphics acceleration comes later.

## Build

GitHub Actions builds the kernel, the device trees and the Alpine root file
system, and publishes them as a release. Download its files to `out/kernel`, then
(Python 3 and LLVM needed):

```
boot/build.sh
python tools/mkboot.py --stock boot.bin --append nr_cpus=1 --out out/clock-1.img
python tools/mkboot.py --stock boot.bin --out out/clock-2.img
python tools/mkboot.py --stock boot.bin --dtb clock-usb.dtb --out out/clock-3.img
python tools/mkboot.py --stock boot.bin --dtb clock-touch.dtb --out out/clock-4.img
python tools/mkboot.py --stock boot.bin --dtb clock-ui.dtb --timezone UTC0 --out out/clock-5.img
python tools/mkboot.py --stock boot.bin --dtb clock-wifi.dtb --firmware firmware --out out/clock-6.img
```

`boot.bin` is your own clock's boot partition; the image header is copied from
it. `firmware` holds your clock's own Wi-Fi files, which are not in this repo:
`ROMv2_lm_patch_1_0_hdr.bin`, `ROMv2_lm_patch_1_1_hdr.bin`, `WIFI_RAM_CODE_8167`
and `WMT_SOC.cfg` from Android's `/vendor/firmware`, and `WIFI_NVRAM`, which is
`APCFG/APRDEB/WIFI` in the `nvdata` partition (calibration and MAC address). `python tools/qemu_test.py --out out/qemu.png` tries the kernel in QEMU first.

## Run

Only on an unlocked X04G, with a full backup of its eMMC:

```
fastboot boot out/clock-1.img
```

From image 3 on, the clock appears on the PC as a USB serial port after a few
seconds. Open it in any terminal program, or run single commands from Windows:

```
powershell -ExecutionPolicy Bypass -File tools\clock.ps1 "uname -a"
```

To join a Wi-Fi network, use the **Wi-Fi** button on the clock, or run
`tools\wifi.ps1` the same way; it asks for the password. `tools/screenshot.py` saves
a picture of the clock's screen.

The shell has no password: anyone with the cable is root.

Use `boot`, never `flash`. Hold the power button for about 10 seconds to return
to Android.


## Notes

X draws with the processor; the display chip itself mixes in the see-through keyboard,
which `ui/clock-pad.c` draws on a layer of its own.

**Starting from storage:** LK needs two things that `fastboot boot` does not: a ramdisk that is not
empty and, for recovery, the original's device tree overlay. `boot/clock-boot.c`, `tools/mkboot.py`
and `recovery/make-recovery.ps1` take care of both. `fastboot reboot recovery` does nothing on this
clock; the buttons do. On a normal start LK puts its picture 1 MB lower than otherwise, so
`boot/shim.S` tells the display chip where ours is.

**Wi-Fi firmware:** `rootfs/clock-firmware` takes it from Android's `vendor` partition and the
calibration from `nvdata`, or both from an installed Linux. `boot/clock-super.c` finds `vendor`
inside `super`.
