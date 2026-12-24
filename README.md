# Linux on the Xiaomi Mi Smart Clock

Linux 7.4 with an Alpine user space for the Mi Smart Clock (X04G, MediaTek
MT8167, 4x Cortex-A35, 1 GiB RAM, 800x480 screen). It can be tried
from RAM, or installed in place of Android.

**Status (2026-12-24): installed on a real clock, and all six images below work.** Alpine Linux
runs on all four CPU cores with 980 MiB of RAM and starts in under a second. It has
a touch interface with four clock faces and a menu. It takes the time from the clock's own time chip, gives a
root shell over the USB cable, and has Wi-Fi ready about two seconds after the start;
networks are joined with an on-screen keyboard. The longest run so far is 23
minutes.

**Updates:** *Info*, then *Update* on the clock installs the newest build of GitHub
Actions over Wi-Fi. The new kernel starts from the running one, so nothing is
stored; the Wi-Fi login comes along. This has worked on the clock (build 19 to 20).

**Installing:** **Info**, **Install** erases Android and joins its `super`, `cache` and
`userdata` partitions into one Linux disk of 3.4 GB. Linux goes into `boot`; updates then
replace only that. The other partitions are locked, and the partition table stays as it
is. This has worked on the clock (build 26): it starts Linux by itself and keeps its files
and Wi-Fi login. Make a backup first: nothing else brings Android back.

**Using it from a PC:** double-click `clock-terminal.bat` (Windows) for a root command line
over the USB cable. `apk add htop` installs a program, `apk search`, `apk del` and
`apk upgrade` find, remove and update them. Programs run as text in that window; there is
no desktop yet. Close it before you use the other tools here: they share the connection.
`tools\push.ps1 <file> <path on the clock>` copies a file and checks it.

**Sound:** the speaker works (the microphones are left off). On the clock, `/clock-sound test`
plays a quiet tone, `/clock-sound play music.wav` a file, and `/clock-sound volume 6` sets
the volume, from 0 to 10. Other programs play through ALSA's
default device, several at a time; the amplifier is only on while something plays.
The volume can also be set with the clock's volume buttons and under **Settings**.

**Clock faces:** swipe left or right on the clock for the next face (digital, analog, words,
night), or pick one in the menu at the top left. The menu also has the settings, Wi-Fi,
information, updates, the text console and restart.

**Middle button:** a short press turns the screen off or on; a touch also turns it on.

**Bluetooth speaker:** **Bluetooth** in the menu turns it on and pairs a phone; compare the
code on both screens. Music opens a page with the song, artist, app and phone, and buttons
to pause and skip. The chip announces Secure Connections, but no data gets through with it,
so it is switched off. The clock is only visible while it pairs, for 3 minutes at most.

**Chromium:** `apk add chromium`, then open it from the desktop's menu. It runs as a user of its
own, with its sandbox on (`rootfs/clock-browser`). With 1 GB of memory, keep to a tab or two.

**Your PC's mouse and keyboard:** `clock-control.bat` opens a window on Windows that passes them
to the clock over the USB cable: to the desktop after a click into it, until F12, and on the
clock face as taps. Keys can be held, which the keyboard on the screen cannot do.

**Desktop:** **Desktop** in the menu opens LXQt, or installs it first (670 MB). "LXQt
(GPU)" is the same with the windows put together by the GPU ([gpu/](gpu/README.md)); a picture
in `/root/background.jpg` becomes its background. JWM, IceWM and
Xfce are offered as well, and a file in `/etc/clock/desktops` adds others (see
`rootfs/clock-desktop`). The screen works as a touchpad: slide, tap to click, hold and slide
to drag, hold and let go for a right click, two fingers to scroll. A tap with two fingers
shows the keyboard. The clock button on the panel, or the keyboard's **Clock** key, goes
back to the clock.
X draws with the processor; the display chip itself mixes in the see-through keyboard,
which `ui/clock-pad.c` draws on a layer of its own.

**Fastboot after that:** `adb reboot bootloader` needs Android, so it is gone. Linux writes
`boot` itself (`/clock-disk write-boot`). As a way back, keep an image made with `--zstd`
and your firmware in `recovery` (both volume buttons at power-on). With
`--stock recovery.bin --append "no-disk from-recovery"` it stays in memory, also when the
installed system is damaged. If only `boot` is damaged, join Wi-Fi there and run
`/clock-update fetch && /clock-disk write-boot /tmp/update/boot.gz`.

**Starting without a PC:** an image made with `--stock recovery.bin` works from the
`recovery` partition (`fastboot flash recovery`), leaving Android in `boot`. Hold
both volume buttons while the clock powers on to start it. From storage, LK needs
two things that `fastboot boot` does not: a ramdisk that is not empty and, for
recovery, the original's device tree overlay. `tools/mkboot.py` takes care of both.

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

## Layout

```
kernel/   source version, configuration, device trees, early screen console
boot/     the code between the bootloader and Linux
rootfs/   the first program Linux starts
ui/       the touch interface
wifi/     starts the Wi-Fi chip
tools/    boot image builder, QEMU test, commands over USB
```

GPL-2.0. The Wi-Fi driver is MediaTek's. The interface uses the Aileron font (CC0). The kernel is mainline Linux plus the MT8167 work of
[Luca Leonardo Scorcia](https://github.com/lscorcia/linux).
