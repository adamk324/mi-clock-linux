#!/bin/sh
# desktop.sh run|stop: LXQt with the GPU putting the windows together (Wayland, labwc).
# An experiment for the GPU test start; the usual desktop is /clock-desktop.
# OpenGL, not Vulkan: labwc's Vulkan drawing causes GPU faults. And a plain background, not the
# file manager's: that is one more full-screen picture for the GPU to mix in each time.
# There is no udevd here: /root/gpu/lib has libudev-zero, which finds the input devices without it.
run=/run/desktop; conf=$run/labwc
case $1 in
run)
	[ ! -e $run/on ] || { echo "a desktop is running already"; exit 1; }
	mountpoint -q /dev/shm || { mkdir -p -m 1777 /dev/shm; mount -t tmpfs -o size=128m shm /dev/shm; }
	modprobe clockdrm; modprobe clk-mt8167-mfgcfg
	[ -d /sys/module/powervr ] || modprobe powervr exp_hw_support=1 gpuid=22.67.54.30
	card=; gpu=; for c in /sys/class/drm/card[0-9] /sys/class/drm/renderD*; do
		case $(readlink -f $c/device/driver)/${c##*/} in
		*/clockdrm/card*) card=/dev/dri/${c##*/} ;;
		*/powervr/renderD*) gpu=/dev/dri/${c##*/} ;;
		esac; done
	[ -n "$card" ] && [ -n "$gpu" ] || { echo "no display or no GPU"; exit 1; }
	rm -rf $run; mkdir -p -m 700 $run $run/user $conf; touch $run/on
	/clock-pad /dev/input/event0 > $run/pad.log 2>&1 & pad=$!
	i=0; until [ -s $run/devices ] || [ $i = 30 ]; do sleep 0.1; i=$((i + 1)); done
	cat > $conf/rc.xml <<-'X'
		<?xml version="1.0"?>
		<labwc_config>
		<core><gap>0</gap></core>
		<theme><name></name><font place="ActiveWindow"><name>DejaVu Sans</name><size>11</size></font></theme>
		<keyboard><default/></keyboard>
		<mouse><default/></mouse>
		<libinput><device category="default"><accelProfile>flat</accelProfile><pointerSpeed>0</pointerSpeed></device></libinput>
		</labwc_config>
	X
	picture=; for f in /root/background.jpg /root/background.png; do [ ! -s $f ] || picture="-m fill -i $f"; done
	cat > $conf/autostart <<-X
		wlr-randr --output DSI-1 --transform ${TURN:-90} > $run/turn.log 2>&1
		swaybg -c "#1c2733" $picture > $run/background.log 2>&1 &
		lxqt-panel > $run/panel.log 2>&1 &
	X
	cat > $run/session <<-X
		#!/bin/sh
		unset WAYLAND_DISPLAY DISPLAY
		export XDG_RUNTIME_DIR=$run/user XDG_CONFIG_HOME=/root/.config HOME=/root LANG=C.UTF-8 SHELL=/bin/sh
		export XDG_MENU_PREFIX=lxqt- XDG_CONFIG_DIRS=/etc:/etc/xdg:/usr/share XDG_CURRENT_DESKTOP=LXQt:labwc:wlroots XDG_SESSION_TYPE=wayland QT_QPA_PLATFORM=wayland QT_QPA_PLATFORMTHEME=lxqt QT_QUICK_BACKEND=software
		export LIBSEAT_BACKEND=seatd WLR_DRM_DEVICES=$card WLR_RENDER_DRM_DEVICE=$gpu
		export WLR_RENDERER=gles2 MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink
		export VK_DRIVER_FILES=/root/gpu/icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 XDG_CACHE_HOME=/tmp
		exec dbus-run-session -- env $EXTRA LD_LIBRARY_PATH=/root/gpu/lib LD_PRELOAD=/root/gpu/gbm-display.so labwc -C $conf ${DEBUG:+-d}
	X
	chmod +x $run/session
	SEATD_VTBOUND=0 seatd > $run/seatd.log 2>&1 & seat=$!
	sleep 0.5; cd /root; $run/session > $run/session.log 2>&1
	kill $pad $seat 2>/dev/null; wait $pad $seat 2>/dev/null
	# The drivers stay, idle: the display's gives the screen back to the clock by itself.
	cp $run/*.log /tmp/ 2>/dev/null; rm -rf $run
	;;
stop)	killall labwc 2>/dev/null; i=0; while pidof labwc > /dev/null && [ $i -lt 30 ]; do sleep 0.1; i=$((i + 1)); done; killall -9 labwc 2>/dev/null ;;
esac
