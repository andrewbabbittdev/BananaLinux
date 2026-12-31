#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# The Linux host, its display libraries and the native UI. Run by peanuts-native.mk, which downloads and checks the
# archives, patches Peanuts and sets PN_* and BANANA_SDK.
set -euo pipefail
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
: "${BANANA_SDK:?}" "${PN_SOURCE:?}" "${PN_OUT:?}" "${PN_DOWNLOADS:?}" "${PN_CLANG:?}" "${PN_CMAKE:?}" "${PN_JOBS:?}"
OUT=$PN_OUT
DOWNLOADS=$PN_DOWNLOADS
CMAKE=$PN_CMAKE
JOBS=$PN_JOBS
export PN_DEPS="$OUT/deps"
SYSROOT="$BANANA_SDK/aarch64-buildroot-linux-gnu/sysroot"
export PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
export PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig"
mkdir -p "$OUT/dependency-source" "$PN_DEPS" "$OUT/app/bin" "$OUT/app/lib"

for name in SDL3-3.4.10 vulkan-headers-1.4.359 vulkan-loader-1.4.359; do
    tar -xf "$DOWNLOADS/$name.tar.gz" -C "$OUT/dependency-source"
done

COMMON=(
    -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$HERE/toolchain.cmake"
    "-DCMAKE_MAKE_PROGRAM=$BANANA_SDK/bin/ninja" "-DPKG_CONFIG_EXECUTABLE=$BANANA_SDK/bin/pkg-config"
    "-DCMAKE_INSTALL_PREFIX=$PN_DEPS" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release
)
"$CMAKE" -S "$OUT/dependency-source/Vulkan-Headers-1.4.359" -B "$OUT/headers-build" "${COMMON[@]}"
"$CMAKE" --install "$OUT/headers-build"
"$CMAKE" -S "$OUT/dependency-source/SDL3-3.4.10" -B "$OUT/sdl-build" "${COMMON[@]}" \
    -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF \
    -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_OPENGL=OFF \
    -DSDL_OPENGLES=ON -DSDL_VULKAN=ON -DSDL_KMSDRM=ON -DSDL_ALSA=ON -DSDL_ALSA_SHARED=ON \
    -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF \
    -DSDL_LIBUDEV=OFF -DSDL_DBUS=OFF -DSDL_HIDAPI=OFF
"$CMAKE" --build "$OUT/sdl-build" -j "$JOBS"
"$CMAKE" --install "$OUT/sdl-build"
"$CMAKE" -S "$OUT/dependency-source/Vulkan-Loader-1.4.359" -B "$OUT/loader-build" "${COMMON[@]}" \
    "-DVULKAN_HEADERS_INSTALL_DIR=$PN_DEPS" -DBUILD_TESTS=OFF -DBUILD_WSI_XCB_SUPPORT=OFF \
    -DBUILD_WSI_XLIB_SUPPORT=OFF -DBUILD_WSI_WAYLAND_SUPPORT=OFF -DBUILD_WSI_DIRECTFB_SUPPORT=OFF
"$CMAKE" --build "$OUT/loader-build" -j "$JOBS"
"$CMAKE" --install "$OUT/loader-build"

# Game movies and sounds: only these decoders, in FFmpeg's LGPL configuration.
tar -xf "$DOWNLOADS/ffmpeg-8.1.4.tar.xz" -C "$OUT/dependency-source"
mkdir -p "$OUT/ffmpeg-build"
(
    cd "$OUT/ffmpeg-build"
    "$OUT/dependency-source/ffmpeg-8.1.4/configure" --prefix="$PN_DEPS" --libdir="$PN_DEPS/lib" \
        --enable-cross-compile --target-os=linux --arch=aarch64 \
        --cross-prefix="$BANANA_SDK/bin/aarch64-none-linux-gnu-" \
        --disable-autodetect --disable-everything --disable-programs --disable-doc --disable-network \
        --disable-avdevice --disable-avformat --disable-avfilter \
        --disable-static --enable-shared --enable-decoder=h264,hevc,aac
    make -j "$JOBS"
    make install
)

"$CMAKE" -S "$PN_SOURCE/linux/host" -B "$OUT/banana-host-build" "${COMMON[@]}" \
    -DGAME=generic -DNX_LSFG=ON "-DNX_SYSROOT=$PN_DEPS" "-DPN_BANANA_DIR=$HERE" \
    -DPython3_EXECUTABLE="$(command -v python3)"
"$CMAKE" --build "$OUT/banana-host-build" -j "$JOBS"
make -C "$HERE" device OUT="$OUT" SDK="$BANANA_SDK"
cp "$OUT/banana-host-build/nxhost_generic" "$OUT/app/bin/"
cp "$OUT"/banana-host-build/libpn_mod_*.so "$OUT/app/lib/"
cp -L --remove-destination "$PN_DEPS/lib/libSDL3.so.0" "$OUT/app/lib/"
for name in libavcodec.so.62 libavutil.so.60 libswscale.so.9 libswresample.so.6; do
    cp -L --remove-destination "$PN_DEPS/lib/$name" "$OUT/app/lib/"
done
mkdir -p "$OUT/app/licenses"
cp "$OUT/dependency-source/ffmpeg-8.1.4/COPYING.LGPLv2.1" "$OUT/app/licenses/FFmpeg-LGPLv2.1"
cp "$PN_SOURCE/third_party/zerofg/LICENSE" "$OUT/app/licenses/ZeroFG-Apache-2.0"
cp "$PN_SOURCE/engine/gfx/vk_android/lsfg/COPYING" "$OUT/app/licenses/lsfg-GPL-3.0"
cp -L --remove-destination "$PN_DEPS/lib/libvulkan.so" "$PN_DEPS/lib/libvulkan.so.1" "$OUT/app/lib/"
basename "$PN_SOURCE" | sed 's/^peanuts-native-//' > "$OUT/app/SOURCE"
