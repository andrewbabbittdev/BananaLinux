#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
APP=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
export LD_LIBRARY_PATH="$APP/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
exec "$APP/runtime/cpython/bin/python3.14" "$@"
