#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# What a game's preparation runs on the handheld: the translator, the tools, Python and the profiles. Run by
# peanuts-native.mk after build-host.sh.
set -euo pipefail
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
: "${BANANA_SDK:?}" "${PN_SOURCE:?}" "${PN_OUT:?}" "${PN_DOWNLOADS:?}" "${PN_CLANG:?}" "${PN_CMAKE:?}" "${PN_JOBS:?}"
OUT=$PN_OUT
DOWNLOADS=$PN_DOWNLOADS
CMAKE=$PN_CMAKE
JOBS=$PN_JOBS
SRC=$PN_SOURCE
export PN_DEPS="$OUT/deps"
SYSROOT="$BANANA_SDK/aarch64-buildroot-linux-gnu/sysroot"
mkdir -p "$OUT/dependency-source" "$OUT/app/runtime" "$OUT/native"
export PKG_CONFIG_SYSROOT_DIR="$SYSROOT"
export PKG_CONFIG_LIBDIR="$SYSROOT/usr/lib/pkgconfig"
CC="$BANANA_SDK/bin/aarch64-none-linux-gnu-gcc"
CXX="$BANANA_SDK/bin/aarch64-none-linux-gnu-g++"
PYTHON=$(command -v python3) # the build's own 3.14 (host-python3)

for name in Python-3.14.7.tar.xz zstd-1.5.7.tar.zst \
        spirv-tools-b707790a898e44038547df54580022fc1cf89c3d.tar.gz \
        spirv-headers-29981f65241605e08b0ede4cfeb999fe3b723c6a.tar.gz; do
    tar -xf "$DOWNLOADS/$name" -C "$OUT/dependency-source"
done

COMMON=(
    -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$HERE/toolchain.cmake"
    "-DCMAKE_MAKE_PROGRAM=$BANANA_SDK/bin/ninja" "-DPKG_CONFIG_EXECUTABLE=$BANANA_SDK/bin/pkg-config"
    "-DCMAKE_INSTALL_PREFIX=$PN_DEPS" -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_BUILD_TYPE=Release
)
"$CMAKE" -S "$OUT/dependency-source/zstd-1.5.7/build/cmake" -B "$OUT/zstd-build" "${COMMON[@]}" \
    -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF -DZSTD_BUILD_STATIC=OFF -DZSTD_BUILD_SHARED=ON
"$CMAKE" --build "$OUT/zstd-build" -j "$JOBS"
"$CMAKE" --install "$OUT/zstd-build"

mkdir -p "$OUT/python-build"
if [ ! -f "$OUT/python-build/Makefile" ]; then
    (
        cd "$OUT/python-build"
        CC="$CC" CXX="$CXX" CPPFLAGS="-I$PN_DEPS/include" \
        LDFLAGS="-L$PN_DEPS/lib -Wl,-rpath,\$ORIGIN/../lib" \
        LIBZSTD_CFLAGS="-I$PN_DEPS/include" LIBZSTD_LIBS="-L$PN_DEPS/lib -lzstd" \
        ac_cv_file__dev_ptmx=yes ac_cv_file__dev_ptc=no \
        py_cv_module__ssl=n/a py_cv_module__hashlib=n/a \
            "$OUT/dependency-source/Python-3.14.7/configure" \
                --build="$(gcc -dumpmachine)" --host=aarch64-none-linux-gnu \
                "--prefix=$OUT/python-install" "--with-build-python=$PYTHON" \
                --enable-shared --enable-ipv6 --without-ensurepip --disable-test-modules --disable-install-test-suites
    )
fi
make -C "$OUT/python-build" -j "$JOBS"
make -C "$OUT/python-build" install

TOOLS="$OUT/dependency-source/SPIRV-Tools-b707790a898e44038547df54580022fc1cf89c3d"
HEADERS="$OUT/dependency-source/SPIRV-Headers-29981f65241605e08b0ede4cfeb999fe3b723c6a"
"$CMAKE" -S "$TOOLS" -B "$OUT/spirv-build" "${COMMON[@]}" \
    "-DSPIRV-Headers_SOURCE_DIR=$HEADERS" -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_SKIP_TESTS=ON \
    -DSPIRV_TOOLS_BUILD_STATIC=OFF -DSPIRV_TOOLS_BUILD_SHARED=ON \
    -DPython3_EXECUTABLE="$PYTHON"
FORCED_BUILD_VERSION_DESCRIPTION=b707790a898e44038547df54580022fc1cf89c3d \
    "$PYTHON" "$TOOLS/utils/update_build_version.py" "$TOOLS/CHANGES" "$OUT/spirv-build/build-version.inc"
FORCED_BUILD_VERSION_DESCRIPTION=b707790a898e44038547df54580022fc1cf89c3d \
    "$CMAKE" --build "$OUT/spirv-build" --target SPIRV-Tools-shared -j "$JOBS"
cp "$OUT/spirv-build/source/libSPIRV-Tools-shared.so" "$OUT/app/lib/"
cp -L --remove-destination "$PN_DEPS/lib/libzstd.so.1" "$OUT/app/lib/"

PN_DOWNLOADS="$DOWNLOADS" bash "$HERE/build-translator.sh" "$SRC" "$OUT"
cp "$OUT/libdmsh_xlate.so" "$OUT/app/lib/"
mkdir -p "$OUT/app/licenses"
cp "$OUT/dotnet-LICENSE.txt" "$OUT/dotnet-ThirdPartyNotices.txt" "$OUT/app/licenses/"
sh "$SRC/packer/rwspin_native/build.sh" "$OUT/app/lib/libdmsh_rwspin.so" "$CC"
sh "$SRC/packer/vk_android_spv_native/build.sh" "$OUT/app/lib/libdmsh_spvn.so" "$CC"
sh "$SRC/third_party/zstd-zbic/build.sh" "$OUT/app/lib/libzbicdec.so" "$CC"
sh "$SRC/third_party/ooz/build.sh" "$OUT/app/bin/unoodle" "$CXX"
for module in nxaes nxyaz0; do
    "$CC" -shared -fPIC -O2 "-I$OUT/python-install/include/python3.14" \
        -o "$OUT/native/_$module.so" "$SRC/engine/peanuts/pack_worker/$module.c"
done
"$PYTHON" -I "$HERE/stage-runtime.py" "$SRC" "$OUT/app" "$DOWNLOADS" "$OUT/python-install" "$OUT/native" \
    "$BANANA_SDK/bin/aarch64-none-linux-gnu-strip"
