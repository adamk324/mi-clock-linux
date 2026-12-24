#!/bin/sh
# showgl.sh cpu|gpu [seconds] [gl|own]: moving graphics on the clock's screen
modprobe clockdrm; export XDG_CACHE_HOME=/tmp EGL_PLATFORM=surfaceless
if [ "$1" = gpu ]; then
	modprobe clk-mt8167-mfgcfg
	[ -e /dev/dri/renderD128 ] || modprobe powervr exp_hw_support=1 gpuid=22.67.54.30
	export VK_DRIVER_FILES=/root/gpu/icd.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
	export MESA_LOADER_DRIVER_OVERRIDE=zink GALLIUM_DRIVER=zink
else
	export LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe
fi
timeout $((${2:-15} + 10)) /root/gpu/show ${3:-gl} ${2:-15} 2>&1 | grep -v 'FINISHME\|not a conformant'
dmesg | grep -i 'powervr\|pvr' | grep -i 'reset\|fault\|error\|fail' | tail -n 8 | cut -c1-150
