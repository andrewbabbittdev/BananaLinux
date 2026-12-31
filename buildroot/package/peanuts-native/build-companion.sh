#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Upstream's companion releases carry no linux-aarch64 module, so until they do a player builds the
# handheld's one on a PC and copies it to the card. Not part of the image.
set -euo pipefail
HERE=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
ROOT=$(CDPATH='' cd -- "$HERE/../../.." && pwd)
SDK=${BANANA_SDK:-"$ROOT/output/rgdds/host"}
OUT=${PN_OUT:-"$ROOT/output/peanuts-native"}
DOWNLOADS=${PN_DOWNLOADS:-"$OUT/downloads"}
REV=2d79305d5bfb21d644a359fb84ffb4c29be853f2
PEANUTS_REV=cd676cc6d68df43675f784ad2942ad8f6ce42a57
WORK="$OUT/companion-build"
GCC="$SDK/bin/aarch64-none-linux-gnu"
ALL="brilliant-diamond shining-pearl luminescent-platinum sword shield legends-arceus legends-za"
[ $# -gt 0 ] || set -- $ALL
for name; do
    case " $ALL " in *" $name "*) ;; *) echo "Usage: $0 [$ALL]" >&2; exit 2 ;; esac
done
test -x "$GCC-g++" || { echo "No cross compiler at $GCC-g++. Run 'make rgdds' first, or set BANANA_SDK." >&2; exit 1; }

fetch() {
    local name=$1 url=$2 hash=$3
    if [ ! -f "$DOWNLOADS/$name" ]; then
        curl --fail --location --retry 3 "$url" -o "$DOWNLOADS/$name.part"
        mv "$DOWNLOADS/$name.part" "$DOWNLOADS/$name"
    fi
    printf '%s  %s\n' "$hash" "$DOWNLOADS/$name" | sha256sum --check --status
}
mkdir -p "$DOWNLOADS"
fetch "eden-duo-companions-$REV.tar.gz" "https://github.com/igawa6/eden-duo-companions/archive/$REV.tar.gz" \
    6a8cc6947fead5445954a78f5c226375b5d7d3d4dfce4c82381c955eb13076b5
fetch lz4-1.10.0.tar.gz https://github.com/lz4/lz4/releases/download/v1.10.0/lz4-1.10.0.tar.gz \
    537512904744b35e232912055ccf8ec66d768639ff3abe5788d90d792ec5f48b
fetch "peanuts-native-$PEANUTS_REV.tar.gz" "https://github.com/igawa6/peanuts-native/archive/$PEANUTS_REV.tar.gz" \
    b8e2651139b0fd29ea0c5976e94b45e832e74bfb814b469a5c4f57b34d987cdf

rm -rf "$WORK"
mkdir -p "$WORK/include/core"
tar -xf "$DOWNLOADS/eden-duo-companions-$REV.tar.gz" -C "$WORK"
tar -xf "$DOWNLOADS/lz4-1.10.0.tar.gz" -C "$WORK"
tar -xf "$DOWNLOADS/peanuts-native-$PEANUTS_REV.tar.gz" -C "$WORK"
# The headers must match the host that loads the module, so it gets the same patches
HOST="$WORK/peanuts-native-$PEANUTS_REV"
for patch in "$HERE"/*.patch; do
    patch --batch --forward --quiet -d "$HOST" -p1 < "$patch"
done
SRC="$WORK/eden-duo-companions-$REV"
MODULES="$SRC/native/modules"
LZ4="$WORK/lz4-1.10.0/lib"
ln -s "$HOST/engine/peanuts/rt/mods" "$WORK/include/core/mods"
BC="$HOST/third_party/bc_decoder"
INCLUDES=(-I"$MODULES" -I"$WORK/include" -I"$BC" -I"$LZ4" -idirafter "$HOST/third_party")
"$GCC-gcc" -O2 -fPIC -ffunction-sections -fdata-sections -c "$LZ4/lz4.c" -o "$WORK/lz4.o"
cp "$MODULES/lp_profile.h" "$WORK/lp_profile.h"

# build_companion <folder> <upstream package> <title ID> <exports> <source or -flag>...
# The sources and export lists are upstream's (native/modules/CMakeLists.txt). Its CMake project is not used: it
# wants the sources of every other game's module too.
build_companion() {
    local name=$1 package=$2 title=$3 exports=$4 arg
    shift 4
    local module="$title.so" args=() folder
    case "$name" in
        brilliant-diamond) folder="Pokémon Brilliant Diamond" ;;
        shining-pearl) folder="Pokémon Shining Pearl" ;;
        luminescent-platinum) folder="Pokémon Luminescent Platinum" ;;
        sword) folder="Pokémon Sword" ;;
        shield) folder="Pokémon Shield" ;;
        legends-arceus) folder="Pokémon Legends Arceus" ;;
        legends-za) folder="Pokémon Legends Z-A" ;;
    esac
    local dest="$OUT/companions/$folder"
    for arg; do
        case "$arg" in
            ooz) args+=("$MODULES"/third_party/ooz/{kraken,lzna,bitknit,oozlib}.cpp) ;;
            *.cpp) args+=("$MODULES/$arg") ;;
            *) args+=("$arg") ;;
        esac
    done
    printf 'Building %s\n' "$name"
    { printf '{ global:'; printf ' eden_dsmod_get_%s;' $exports; printf ' local: *; };\n'; } > "$WORK/$name.exports"
    "$GCC-g++" -std=c++20 -O2 -shared -fPIC -fvisibility=hidden -fvisibility-inlines-hidden \
        -ffunction-sections -fdata-sections -pthread "-ffile-prefix-map=$WORK=." "${INCLUDES[@]}" \
        "${args[@]}" "$BC/bc_decoder.cpp" \
        -Wl,--gc-sections -Wl,--no-undefined "-Wl,--version-script=$WORK/$name.exports" \
        -o "$WORK/$module"
    "$GCC-strip" --strip-all "$WORK/$module"
    rm -rf "$dest"
    mkdir -p "$dest"
    cp -R "$SRC/packages/$package/." "$dest/"
    # Upstream's modules for other platforms are not in its sources, only their checksums
    cp "$SRC/LICENSE" "$dest/eden-duo-companions-LICENSE"
    cp "$LZ4/LICENSE" "$dest/lz4-LICENSE"
    case " $* " in *" ooz "*) cp "$MODULES/third_party/ooz/COPYING" "$dest/ooz-COPYING" ;; esac
    install -D -m 0755 "$WORK/$module" "$dest/dualscreen/modules/linux-aarch64/$module"
    python3 - "$dest" "$title" <<'EOF'
import hashlib
import json
from pathlib import Path
import sys

root = Path(sys.argv[1])
title = sys.argv[2]
module = f"modules/linux-aarch64/{title}.so"
digest = hashlib.sha256((root / "dualscreen" / module).read_bytes()).hexdigest()
package = json.loads((root / "package.json").read_text(encoding="utf-8"))
manifest = json.loads((root / "dualscreen/manifest.json").read_text(encoding="utf-8"))
package["module"]["libraries"] = {"linux-aarch64": {"path": module, "sha256": digest}}
# The runtime wants the same module block in both
manifest["module"] = package["module"]
for path, data in ((root / "package.json", package), (root / "dualscreen/manifest.json", manifest)):
    data["title_id"] = title
    path.write_text(json.dumps(data, ensure_ascii=False, separators=(",", ":")) + "\n", encoding="utf-8")
EOF
}

# Luminescent Platinum is Brilliant Diamond's program. Builds that keep saves apart give it a title ID of its own,
# and both the host and the module match on that ID, so it gets its own package.
diamond() {
    sed "s/UINT64_C(0x0100000011D90000)/UINT64_C(0x$3)/" "$WORK/lp_profile.h" > "$MODULES/lp_profile.h"
    grep -q "UINT64_C(0x$3)" "$MODULES/lp_profile.h"
    build_companion "$1" "$2" "$3" "module extensions font_extensions write_extensions" \
        0100000011D90000.cpp lp_live.cpp lp_assets.cpp lp_poketch.cpp lp_unity.cpp "$WORK/lz4.o"
}
swsh() {
    local title=$3
    build_companion "$1" "$2" "$title" "module extensions font_extensions" -DSW_MODULE_TITLE_ID="0x${title}ULL" \
        "${@:4}" 0100ABF008968000.cpp sw_ui_images.cpp sw_modfont.cpp acnh_tex.cpp "$WORK/lz4.o"
}

for name; do
    case "$name" in
        brilliant-diamond) diamond "$name" LuminescentPlatinum 0100000011D90000 ;;
        luminescent-platinum) diamond "$name" LuminescentPlatinum 0100000011D94000 ;;
        shining-pearl)
            cp "$WORK/lp_profile.h" "$MODULES/lp_profile.h"
            build_companion "$name" LuminescentPlatinumPearl 010018E011D92000 \
                "module extensions font_extensions write_extensions" -DLP_PEARL=1 \
                0100000011D90000.cpp lp_live.cpp lp_assets.cpp lp_poketch.cpp lp_unity.cpp "$WORK/lz4.o" ;;
        sword) swsh "$name" PokemonSword 0100ABF008968000 ;;
        shield) swsh "$name" PokemonShield 01008DB008C2C000 -DSW_VARIANT_SHIELD=1 ;;
        legends-arceus)
            build_companion "$name" PokemonLegendsArceus 01001F5010DFA000 "module extensions font_extensions" \
                01001F5010DFA000.cpp pla_font.cpp pla_packed_ui.cpp acnh_tex.cpp ooz ;;
        legends-za)
            build_companion "$name" PokemonLegendsZA 0100F43008C44000 \
                "module extensions save_extensions font_extensions" \
                0100F43008C44000.cpp za_live.cpp za_save.cpp za_assets.cpp za_font.cpp ooz ;;
    esac
done

echo "Copy the folders in $OUT/companions to the card's peanuts/companions folder (/data/peanuts/companions)."
