# Linux on the Xiaomi Mi Smart Clock

Turns the Mi Smart Clock (X04G) into a small Linux computer that is still a good clock:
Linux 7.4 with Alpine Linux, in place of Android.

| | | |
|---|---|---|
| ![Clock face](docs/clock.png) | ![Menu](docs/menu.png) | ![Choice of desktops](docs/desktops.png) |
| ![LXQt with a terminal](docs/lxqt.png) | ![SuperTuxKart](docs/supertuxkart.png) | ![Chromium](docs/chromium.png) |

All pictures are from the clock's own screen, 800x480.

| Works | |
|---|---|
| Clock | four faces, brightness, screen off with the middle button |
| Wi-Fi, 2.4 GHz | joined on the clock's own screen |
| Bluetooth speaker | shows the song, the app and the phone |
| Sound | the speaker, for every program; the microphones are off |
| Desktop | LXQt, also with the GPU; the screen is a touchpad, with a keyboard on it |
| Updates | over Wi-Fi, from the clock's menu |
| GPU | OpenGL ES 3.1 on the PowerVR GE8300, experimental ([how](gpu/README.md)) |

**Please read this first.** All of this has been tried on **one** clock. It can go wrong on yours,
and then you need to know how to write a partition back. Installing **erases Android** and
everything in it. There is no warranty, and this is not made or supported by Xiaomi.

## Install it

You need a Mi Smart Clock (X04G, not the Lenovo ones), its USB cable, a Windows PC, and
[Android's platform tools](https://developer.android.com/tools/releases/platform-tools) for
`fastboot`. Take your time for step 1: it is your only way back.

### 1. Back up the whole clock

Use [MTKClient](https://github.com/bkerler/mtkclient) and this
[backup guide](https://github.com/octathorp/x04g_tools/blob/master/howtos/BackupFlash.md), and save the
**partitions** as single files. Our clock needed `--noreconnect` with every MTKClient command. Keep
a second copy on another disk. Never share the backup: it has your clock's own addresses in it.

### 2. Unlock the bootloader

Follow [Unlocking bootloader](https://github.com/octathorp/x04g_tools/blob/master/howtos/FlashCustomImages.md).
This erases your data in Android. Afterwards the clock shows "Orange State" when it starts. That is
normal, and it stays.

### 3. Make your recovery image

Download `mi-clock-linux-recovery.zip` from the
[latest release](https://github.com/adamk324/mi-clock-linux/releases/latest) and unpack it. Drag the backup
of your **recovery** partition onto `make-recovery.bat`. It makes `recovery-linux.img`.

Why not a finished image? The clock's bootloader wants some parts of Xiaomi's own recovery, and
they are not ours to give away. The tool takes them from your backup, on your PC. (On Linux or a
Mac: `python3 tools/mkboot.py --payload recovery.gz --stock recovery.bin --out recovery-linux.img`.)

### 4. Write it to the clock

Start the clock in fastboot mode: the same guide says how, or use `adb reboot bootloader`. Then, with
`vbmeta.bin` from your backup:

```
fastboot --disable-verity --disable-verification flash vbmeta vbmeta.bin
fastboot flash recovery recovery-linux.img
```

Android is still there and still starts as usual. (Our clock had the first of the two commands
done before, by an earlier project.)

### 5. Start Linux from recovery

Turn the clock off. Hold **both volume buttons** while you plug it in, until you see the clock face.
This Linux runs only from memory. It takes its Wi-Fi firmware from your clock's Android, which it
opens read-only. Look around: nothing is written until the next step.

Open the menu at the top left, then **Wi-Fi**, and join your network. If there is no Wi-Fi, stop
here and [open an issue](https://github.com/adamk324/mi-clock-linux/issues): the next step needs it.

### 6. Install

**Info**, **Install**, **Continue**, and the red **Erase**. **This is the point of no return.** The clock
downloads the latest build, writes it to `boot`, and turns the `super`, `cache` and `userdata`
partitions into one Linux disk of 3.4 GB. Leave it plugged in until it says that Linux is
installed, then tap **Restart**. All other partitions are locked while it does this.

The clock now starts Linux by itself. For your time zone, see [below](#good-to-know).

## If something goes wrong

- **The clock does not start Linux any more:** start the one in recovery again, with both volume
  buttons. It stays in memory, whatever is on the disk. Join Wi-Fi there, and either use **Install**
  again, which erases the Linux disk, or put only the start-up part back over USB:
  `/clock-update fetch && /clock-disk write-boot /tmp/update/boot.gz`
- **It hangs:** hold the middle button for about 10 seconds.
- **The power failed during step 6:** the same recovery can finish the installation.
- **Back to Android:** write `boot`, `recovery`, `super`, `cache`, `userdata` and `vbmeta` from your
  backup with MTKClient. Fastboot is hard to reach without Android, but MTKClient does not need
  it. We have written single partitions back like this, but never all of them.

## Use it

**Clock faces:** swipe left or right on the clock for the next face (digital, analog, words,
night), or pick one in the menu at the top left. The menu also has the settings, Wi-Fi,
information, updates, the text console and restart.

**Middle button:** a short press turns the screen off or on; a touch also turns it on.

**Updates:** a blue dot on the menu says that there is a newer build. **Info**, **Update**, **Install**
puts it into `boot`; your files stay.

**Desktop:** **Desktop** in the menu opens LXQt, or installs it first (670 MB). "LXQt
(GPU)" is the same with the windows put together by the GPU ([gpu/](gpu/README.md)); a picture
in `/root/background.jpg` becomes its background. JWM, IceWM and
Xfce are offered as well, and a file in `/etc/clock/desktops` adds others (see
`rootfs/clock-desktop`). The screen works as a touchpad: slide, tap to click, hold and slide
to drag, hold and let go for a right click, two fingers to scroll. A tap with two fingers
shows the keyboard. The clock button on the panel, or the keyboard's **Clock** key, goes
back to the clock.

**Chromium:** `apk add chromium`, then open it from the desktop's menu. It runs as a user of its
own, with its sandbox on (`rootfs/clock-browser`). With 1 GB of memory, keep to a tab or two.

**Bluetooth speaker:** **Bluetooth** in the menu turns it on and pairs a phone; compare the
code on both screens. Music opens a page with the song, artist, app and phone, and buttons
to pause and skip. The chip announces Secure Connections, but no data gets through with it,
so it is switched off. The clock is only visible while it pairs, for 3 minutes at most.

**Sound:** the speaker works (the microphones are left off). On the clock, `/clock-sound test`
plays a quiet tone, `/clock-sound play music.wav` a file, and `/clock-sound volume 6` sets
the volume, from 0 to 10. Other programs play through ALSA's
default device, several at a time; the amplifier is only on while something plays.
The volume can also be set with the clock's volume buttons and under **Settings**.

**A command line on your PC:** double-click `clock-terminal.bat` (Windows, from this repository) with
the clock on the USB cable. `apk add htop` installs a program; `apk search` and `apk del` find and
remove them. `tools\push.ps1 <file> <path on the clock>` copies a file. Only one of these
windows can be open at a time.

**Your PC's mouse and keyboard:** `clock-control.bat` opens a window on Windows that passes them
to the clock over the USB cable: to the desktop after a click into it, until F12, and on the
clock face as taps. Keys can be held, which the keyboard on the screen cannot do.

### Good to know

- **You are root, and there is no password.** Whoever has the USB cable owns the clock. Nothing
  listens on the network.
- **Time zone:** a new installation shows UTC. In the command line:
  `echo 'CET-1CEST,M3.5.0,M10.5.0/3' > /timezone` for Central Europe
  ([others](https://github.com/nayarsystems/posix_tz_db/blob/master/zones.csv)), then restart.
- **It has 1 GB of memory.** Chromium is happy with a tab or two.
- **What is missing:** the microphones, 5 GHz Wi-Fi, alarms.

## How it works

[docs/development.md](docs/development.md) has the way here step by step, how to build it, and how to
try images from memory. [gpu/README.md](gpu/README.md) is about the GPU.

## Layout

```
kernel/   source version, configuration, device trees, early screen console
boot/     the code between the bootloader and Linux
rootfs/   the first program Linux starts
ui/       the touch interface
wifi/     starts the Wi-Fi chip
gpu/      Mesa for the clock's GPU, and tests
recovery/ makes the recovery image from your own backup
tools/    boot image builder, QEMU test, commands over USB
```

GPL-2.0. The Wi-Fi driver is MediaTek's; its firmware is not in this repository or its releases. The interface uses the Aileron font (CC0). The kernel is mainline Linux plus the MT8167 work of
[Luca Leonardo Scorcia](https://github.com/lscorcia/linux).
