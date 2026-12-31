#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
here=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
source=$1
out=$2
test -f "$source/menu.c" && test -f "$source/third_party/stb_truetype.h" || {
    echo "Set MENU_SOURCE to the pinned BananaDS bananads/src directory." >&2
    exit 1
}
mkdir -p "$out/third_party"
cp "$source/menu.c" "$source/menu.h" "$source/lang.c" "$source/lang.h" "$source/ra.h" "$out/"
cp "$source/third_party/stb_truetype.h" "$source/third_party/stb_image.h" "$out/third_party/"
for change in "$here"/menu-patches/*.patch; do
    patch --batch --forward -s -d "$out" -p1 < "$change"
done
