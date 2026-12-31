#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
UI=$1
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/data" "$T/roms/switch"
printf 'theme = dark\nsounds = off\n' > "$T/data/settings.conf"
printf '[switch]\nname = Nintendo Switch\next = nup\nrun = /usr/libexec/banana/run-peanuts %%ROM%%\n' > "$T/systems.conf"
printf 'fixture\n' > "$T/roms/switch/Game = One.NUP"
BANANA_BOARD=rgdds "$UI" --systems "$T/systems.conf" --roms "$T/roms" --data "$T/data" \
    --headless "$T/options" --script 'row Nintendo Switch peanuts_fps; press right; row Nintendo Switch peanuts_mode; press right; press right; row Nintendo Switch peanuts_fit; press right; row Nintendo Switch peanuts_panel; press right; press right; row Nintendo Switch peanuts_lang; press right; row Nintendo Switch peanuts_scale; press right; row Nintendo Switch peanuts_crt; press right; row Nintendo Switch peanuts_learn; press right; row Nintendo Switch peanuts_rumble; press right'
grep -qx 'peanuts_fps = 30' "$T/data/peanuts.conf"
grep -qx 'peanuts_mode = handheld' "$T/data/peanuts.conf"
grep -qx 'peanuts_fit = full' "$T/data/peanuts.conf"
grep -qx 'peanuts_panel = off' "$T/data/peanuts.conf"
grep -qx 'peanuts_lang = en-US' "$T/data/peanuts.conf"
grep -qx 'peanuts_scale = 1.25' "$T/data/peanuts.conf"
grep -qx 'peanuts_crt = 1' "$T/data/peanuts.conf"
grep -qx 'peanuts_learn = off' "$T/data/peanuts.conf"
grep -qx 'peanuts_rumble = off' "$T/data/peanuts.conf"
BANANA_BOARD=rgdds "$UI" --systems "$T/systems.conf" --roms "$T/roms" --data "$T/data" \
    --headless "$T/game" --script 'home switch; press a; wait 2400; press x; press down; press right; press right; press right; press down; press right; press right; press down; press right; press right; press down; press right; press right; press right; press down; press right; press right; press right; press down; press down; press right; press right; press down; press right; press right; press down; press right; press right; press down; press right; press right; press down; press right; press right; press right'
grep -qx 'switch/Game = One.NUP = handheld' "$T/data/switch-per-game-mode.conf"
grep -qx 'switch/Game = One.NUP = 0.75' "$T/data/switch-per-game-scale.conf"
grep -qx 'switch/Game = One.NUP = full' "$T/data/switch-per-game-fit.conf"
grep -qx 'switch/Game = One.NUP = 2' "$T/data/switch-per-game-crt.conf"
grep -qx 'switch/Game = One.NUP = 60' "$T/data/switch-per-game-fps.conf"
grep -qx 'switch/Game = One.NUP = en-US' "$T/data/switch-per-game-lang.conf"
grep -qx 'switch/Game = One.NUP = off' "$T/data/switch-per-game-rumble.conf"
grep -qx 'switch/Game = One.NUP = off' "$T/data/switch-per-game-panel.conf"
grep -qx 'switch/Game = One.NUP = on' "$T/data/switch-per-game-hold60.conf"
grep -qx 'switch/Game = One.NUP = on' "$T/data/switch-per-game-pause.conf"
echo "Peanuts BananaOS settings: passed"
