#!/bin/sh
# desktop.sh run|stop: LXQt with the GPU putting the windows together (Wayland, labwc).
# An experiment for the GPU test start; the usual desktop is /clock-desktop.
# There is no udevd here: /root/gpu/lib has libudev-zero, which finds the input devices without it.
run=/run/desktop; conf=$run/labwc
case $1 in
run)
	[ ! -e $run/on ] || { echo "a desktop is running already"; exit 1; }
	mountpoint -q /dev/shm || { mkdir -p -m 1777 /dev/shm; mount -t tmpfs -o size=128m shm /dev/shm; }
	modprobe clockdrm; modprobe clk-mt8167-mfgcfg
	[ -e /dev/dri/renderD128 ] || modprobe powervr exp_hw_support=1 gpuid=22.67.54.30
	card=; for c in /sys/class/drm/card[0-9]; do
		case $(readlink -f $c/device/driver) in */clockdrm) card=/dev/dri/${c##*/} ;; esac; done
	[ -n "$card" ] || { echo "no display"; exit 1; }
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
	cat > $conf/autostart <<-X
		wlr-randr --output DSI-1 --transform ${TURN:-90} > $run/turn.log 2>&1
		pcmanfm-qt --desktop --profile lxqt > $run/files.log 2>&1 &
		lxqt-panel > $run/panel.log 2>&1 &
	X
	cat > $run/session <<-X
		#!/bin/sh
		unset WAYLAND_DISPLAY DISPLAY
		export XDG_RUNTIME_DIR=$run/user XDG_CONFIG_HOME=/root/.config HOME=/root LANG=C.UTF-8 SHELL=/bin/sh
		export XDG_CURRENT_DESKTOP=LXQt:labwc:wlroots XDG_SESSION_TYPE=wayland QT_QPA_PLATFORM=wayland QT_QPA_PLATFORMTHEME=lxqt QT_QUICK_BACKEND=software
		export LIBSEAT_BACKEND=seatd WLR_DRM_DEVICES=$card WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128
		export WLR_RENDERER=gles2 MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink
		export VK_DRIVER_FILES=/root/gpu/icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 XDG_CACHE_HOME=/tmp
		exec dbus-run-session -- env LD_LIBRARY_PATH=/root/gpu/lib LD_PRELOAD=/root/gpu/gbm-display.so labwc -C $conf ${DEBUG:+-d}
	X
	chmod +x $run/session
	SEATD_VTBOUND=0 seatd > $run/seatd.log 2>&1 & seat=$!
	sleep 0.5; cd /root; $run/session > $run/session.log 2>&1
	kill $pad $seat 2>/dev/null; wait $pad $seat 2>/dev/null
	# No memory for them while the clock face is there. First the display: it can hold on to
	# pictures of the GPU.
	i=0; while ! rmmod clockdrm 2>/dev/null && [ $i -lt 30 ]; do sleep 0.1; i=$((i + 1)); done
	[ -d /sys/module/clockdrm ] || rmmod powervr
	cp $run/*.log /tmp/ 2>/dev/null; rm -rf $run
	;;
stop)	killall labwc 2>/dev/null; i=0; while pidof labwc > /dev/null && [ $i -lt 30 ]; do sleep 0.1; i=$((i + 1)); done; killall -9 labwc 2>/dev/null ;;
esac
