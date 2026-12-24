#!/bin/sh
# Build Mesa's PowerVR driver for the clock, and the first test. Runs in
# alpine:3.22 on an arm64 machine (.github/workflows/gpu.yml does it).
set -e
PORT=e13a0842951bae6c7abf027bcdee7a39eb5921f2	# github.com/leow149/trimui-a133-mainline-port
MESA=01bab9302a6bf0a082c7ba8c49d74427cf10b0cf
cd "$(dirname "$0")"
apk add --no-cache build-base meson ninja git curl patch python3 py3-mako py3-yaml py3-packaging bison flex \
	libdrm-dev expat-dev zlib-dev zstd-dev elfutils-dev vulkan-loader-dev vulkan-headers glslang spirv-tools-dev \
	eudev-dev linux-headers libdisplay-info-dev
mkdir -p ../out/gpu && cd ../out/gpu
git init -q mesa && cd mesa
git fetch -q --depth 1 https://gitlab.freedesktop.org/mesa/mesa.git $MESA && git checkout -qf FETCH_HEAD
for n in 1 2 3 4 5 6 7 8 9 10; do
	name=$(curl -fsSL "https://api.github.com/repos/leow149/trimui-a133-mainline-port/contents/patches/mesa?ref=$PORT" |
		sed -n "s/.*\"name\": \"\($(printf %04d $n)-[^\"]*\)\".*/\1/p")
	curl -fsSL "https://raw.githubusercontent.com/leow149/trimui-a133-mainline-port/$PORT/patches/mesa/$name" | patch -p1 -s
done
meson setup ../build --prefix=/usr --buildtype=release -Dvulkan-drivers=imagination -Dgallium-drivers= \
	-Dplatforms= -Dglx=disabled -Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled \
	-Dllvm=disabled -Dvideo-codecs= -Dtools=
ninja -C ../build
cd ..
glslangValidator -V --vn vert_spv -o vert.h ../../gpu/first.vert
glslangValidator -V --vn frag_spv -o frag.h ../../gpu/first.frag
cc -O2 -Wall -I. ../../gpu/first.c -lvulkan -o first
strip -o libvulkan_powervr_mesa.so build/src/imagination/vulkan/libvulkan_powervr_mesa.so
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"/root/gpu/libvulkan_powervr_mesa.so","api_version":"1.2.0"}}\n' > icd.json
ldd libvulkan_powervr_mesa.so || true
tar -czf gpu-test.tar.gz first libvulkan_powervr_mesa.so icd.json; ls -l gpu-test.tar.gz
