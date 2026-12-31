#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Peanuts' shader translator as a native library (the form its Android app uses), so the runtime carries no .NET.
#   build-translator.sh <patched Peanuts source> <output directory>
# leaves <output directory>/libdmsh_xlate.so. Needs BANANA_SDK, and in PN_DOWNLOADS the pinned .NET SDK and its NuGet
# packages (build machine only; nothing is fetched here).
set -euo pipefail
SRC=$1 OUT=$2
: "${BANANA_SDK:?}" "${PN_DOWNLOADS:?}"
DOWNLOADS=$PN_DOWNLOADS
CROSS=$BANANA_SDK/bin/aarch64-none-linux-gnu
VERSION=10.0.404
[ "$(uname -m)" = x86_64 ] || { echo "The pinned .NET SDK is for an x86_64 build machine." >&2; exit 1; }

archive=$DOWNLOADS/dotnet-sdk-$VERSION-linux-x64.tar.gz
WORK=$OUT/xlate-build
rm -rf "$WORK"
mkdir -p "$WORK/sdk" "$WORK/packer" "$WORK/third_party"
tar -xzf "$archive" -C "$WORK/sdk"
# a copy: MSBuild writes beside each project
cp -r "$SRC/packer/dmsh_xlate" "$SRC/packer/dmsh_xlate_android" "$WORK/packer/"
cp -r "$SRC/third_party/ryujinx" "$WORK/third_party/"
mkdir -p "$WORK/packer/dmsh_xlate_android/obj"
# the preparation refuses a library that doesn't say it was built from the sources beside it
python3 "$SRC/packer/xlate_tree.py" >"$WORK/packer/dmsh_xlate_android/obj/tree.sha"

# .NET passes Clang's --target to whatever links
printf '#!/bin/bash\nargs=()\nfor a in "$@"; do [[ $a == --target=* ]] || args+=("$a"); done\nexec "%s-gcc" "${args[@]}"\n' \
    "$CROSS" >"$WORK/cc"
chmod +x "$WORK/cc"

env -u LD_LIBRARY_PATH DOTNET_CLI_HOME="$WORK/home" NUGET_PACKAGES="$WORK/nuget" DOTNET_NOLOGO=1 \
    DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_SYSTEM_GLOBALIZATION_INVARIANT=1 \
    "$WORK/sdk/dotnet" publish "$WORK/packer/dmsh_xlate_android/dmsh_xlate_android.csproj" -c Release \
    -r linux-arm64 -p:RestoreSources="$DOWNLOADS" -p:NativeLib=Shared -p:OutputType=Library -p:StripSymbols=true -p:LinkerFlavor=bfd \
    -p:CppCompilerAndLinker="$WORK/cc" -p:ObjCopyName="$CROSS-objcopy" \
    -p:SysRoot="$BANANA_SDK/aarch64-buildroot-linux-gnu/sysroot" -p:NoWarn=NETSDK1188 -v quiet -nologo -o "$WORK/out"
cp "$WORK/out/dmsh_xlate.so" "$OUT/libdmsh_xlate.so"
# parts of .NET are compiled into the library
for name in LICENSE.txt ThirdPartyNotices.txt; do
    cp "$WORK/sdk/$name" "$OUT/dotnet-$name"
done
rm -rf "$WORK"
