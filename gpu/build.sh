#!/bin/sh
# Build Mesa's PowerVR driver for the clock, and the first test. Runs in
# alpine:3.22 on an arm64 machine (.github/workflows/gpu.yml does it).
set -e
PORT=e13a0842951bae6c7abf027bcdee7a39eb5921f2	# github.com/leow149/trimui-a133-mainline-port
MESA=01bab9302a6bf0a082c7ba8c49d74427cf10b0cf
cd "$(dirname "$0")"
apk add --no-cache build-base meson ninja git curl patch bash pkgconf python3 py3-mako py3-yaml py3-packaging py3-ply \
	bison flex libdrm-dev expat-dev zlib-dev zlib-static zstd-dev zstd-static elfutils-dev libxml2-dev linux-headers \
	vulkan-loader-dev vulkan-headers glslang spirv-tools-dev \
	wayland-dev wayland-protocols libx11-dev libxcb-dev libxshmfence-dev libxrandr-dev libxext-dev libxfixes-dev \
	llvm20 llvm20-dev llvm20-static clang20 clang20-dev clang20-static lld20 libclc-dev spirv-llvm-translator-dev
export PATH="/usr/lib/llvm20/bin:$PATH"
mkdir -p ../out/gpu && cd ../out/gpu
git init -q mesa && cd mesa
git fetch -q --depth 1 https://gitlab.freedesktop.org/mesa/mesa.git $MESA && git checkout -qf FETCH_HEAD
for p in 0001-pvr-Support-the-v1-simple-internal-parameter-format.patch \
	0002-pvr-Use-16-pixel-units-for-the-terminate-clip-on-16x.patch \
	0003-pvr-Program-the-background-depth-as-F32-on-v1-parame.patch \
	0004-pvr-Make-signals-wait-for-waits-not-consumed-by-any-.patch \
	0005-pvr-Don-t-regenerate-the-render-setup-for-every-dyna.patch \
	0006-pco-Do-2D-RGBA8-and-32-bit-per-channel-image-stores-.patch \
	0007-pvr-Advertise-linear-filtering-for-linear-strided-2D.patch \
	0008-pvr-pco-Fix-fragment-throughput-on-GE8300-HSR-null-d.patch \
	0009-pvr-Support-the-v1-simple-internal-parameter-format-.patch \
	0010-pvr-Don-t-write-the-ISP-tag-for-opaque-objects-that-.patch; do
	curl -fsSL "https://raw.githubusercontent.com/leow149/trimui-a133-mainline-port/$PORT/patches/mesa/$p" | patch -p1 -s
done
options="--buildtype=release -Dvulkan-drivers=imagination -Dgallium-drivers= -Dglx=disabled
	-Degl=disabled -Dgbm=disabled -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dvalgrind=disabled
	-Dlibunwind=disabled -Dbuild-tests=false"
# First Mesa's own compilers for the shaders it brings along; only they need LLVM.
meson setup ../tools $options -Dplatforms= -Dmesa-clc=enabled -Dinstall-mesa-clc=true -Dprecomp-compiler=enabled -Dinstall-precomp-compiler=true
ninja -C ../tools src/compiler/clc/mesa_clc src/compiler/spirv/vtn_bindgen2 \
	src/imagination/pco/uscgen/pco_clc src/imagination/pdsc/pdsc_precomp
mkdir -p ../bin && cp ../tools/src/compiler/clc/mesa_clc ../tools/src/compiler/spirv/vtn_bindgen2 \
	../tools/src/imagination/pco/uscgen/pco_clc ../tools/src/imagination/pdsc/pdsc_precomp ../bin/
export PATH="$(cd ../bin && pwd):$PATH"
# Window support, or every OpenGL program with a window crashes in Zink.
meson setup ../build $options -Dplatforms=wayland,x11 -Dllvm=disabled -Dmesa-clc=system -Dprecomp-compiler=system
ninja -C ../build src/imagination/vulkan/libvulkan_powervr_mesa.so
cd ..
glslangValidator -V --vn vert_spv -o vert.h ../../gpu/first.vert
glslangValidator -V --vn frag_spv -o frag.h ../../gpu/first.frag
cc -O2 -Wall -I. ../../gpu/first.c -lvulkan -o first
strip -o libvulkan_powervr_mesa.so build/src/imagination/vulkan/libvulkan_powervr_mesa.so
printf '{"file_format_version":"1.0.0","ICD":{"library_path":"/root/gpu/libvulkan_powervr_mesa.so","api_version":"1.2.0"}}\n' > icd.json
ldd libvulkan_powervr_mesa.so || true
mkdir -p include && ln -sfn /usr/include/libdrm include/drm	# where Alpine has the drm headers
cc -shared -fPIC -O2 -s -Wall -Iinclude ../../gpu/gbm-display.c -o gbm-display.so
echo 'const char clock_threads[] = "4 MB for each thread";' > threads.c	# see gbm-display.c
cc -shared -fPIC -Wl,-z,stack-size=4194304 threads.c -o threads.so
readelf -lW threads.so | grep GNU_STACK | grep -q 0x400000
tar -czf gpu-test.tar.gz first libvulkan_powervr_mesa.so icd.json; ls -l gpu-test.tar.gz

# What /clock-desktop installs for "LXQt (GPU)"
rm -rf clock-gpu && mkdir clock-gpu
cp libvulkan_powervr_mesa.so gbm-display.so threads.so clock-gpu/
sed 's|/root/gpu|/usr/lib/clock-gpu|' icd.json > clock-gpu/icd.json
cat > clock-gpu/README <<T
libvulkan_powervr_mesa.so: Mesa $MESA (MIT licence, https://gitlab.freedesktop.org/mesa/mesa)
with the patches of https://github.com/leow149/trimui-a133-mainline-port, $PORT.
gbm-display.so, threads.so: gpu/gbm-display.c of https://github.com/adamk324/mi-clock-linux (MIT licence).
T
tar -czf clock-gpu.tar.gz clock-gpu; ls -l clock-gpu.tar.gz; sha256sum clock-gpu.tar.gz
