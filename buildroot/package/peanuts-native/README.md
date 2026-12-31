# Peanuts Native for BananaOS

A built-in Nintendo Switch emulator for the **RG DDS only**, from
[Peanuts Native](https://github.com/igawa6/peanuts-native). It is an image package, not a Store app, and leaves the
other handhelds alone. A game's first start downloads its build kit. No games, console firmware or keys are included or
downloaded.

It has been run on one RG DDS, mostly with Brilliant Diamond. Battery life, sustained temperatures, sleep and resume,
most games and most companions are untested.

## Playing

Put your own `.nup` files in `roms/switch` on the card (`/data/roms/switch`); the extension must be in small letters.
Choose a game on the Nintendo Switch shelf. The first start prepares its code and shaders on the handheld, which takes
a long while and is best done on the charger, with Wi-Fi on for its build kit; B cancels. Later starts reuse that build. A changed NUP or runtime
prepares it again. The NUP is never written.

In a game, the F / HOME button below the touch screen opens the menu when let go. Holding it, X opens the menu, L
switches between the companion and the game panel, and START quits. The menu is BananaDS's, with the stick, D-pad, A
and touch; B goes back. It pauses the game, and offers Resume, Game options, Companion, Quick settings (volume and
brightness), Restart game and Quit game. There are no save states: the runtime has none. If the game cannot write a
save, the menu opens and says so.

The bottom screen shows the game's companion, or else the game panel: play time, clock, battery, frame rate and
tiles for Menu, Companion and Quit. Off switches its backlight off until the menu or keyboard needs it.

When a game asks for text, the BananaOS keyboard appears: A types, B deletes (on an empty field it cancels), X
capitals, L symbols, Y space, START accepts, SELECT cancels, and every key takes touches.

## Settings

Other systems > Per system configurations > Nintendo - Switch, named as in the Android app; X on a game overrides most
of them for that game.

- **Console mode:** Auto runs handheld, or the profile's mode where the game's resolution depends on it.
- **Display:** Fit (16:9), Stretch, or Fill (the whole 5:3 screen, only in games whose profile supports it).
- **Frame generation:** off by default; shows 30 FPS as 60 with ZeroFG or LSFG. LSFG needs your own `Lossless.dll`
  (from Lossless Scaling) in the card's `bios` folder; Motion estimation resolution applies to it alone.
- **Hold 60 fps:** only in games whose profile has rows for it.
- **Pause on return:** off by default, so the game goes on after a sleep; on, it waits in its menu.

A frame rate or console mode the game does not support stops the start with an explanation.

## Files

```
/data/roms/switch/                      games (.nup)
/data/saves/switch/<game>/              saves (not part of the Home server's save sync)
/data/bios/Lossless.dll                 your own, for LSFG (optional)
/data/peanuts/packs/                    prepared games (large; made again if deleted)
/data/peanuts/cache/kits/               downloaded build kits
/data/peanuts/cache/games/<game>/       shader caches, temporary files and the save being written
/data/peanuts/profiles/<title>/         your own profile for a title (optional)
/data/peanuts/companions/<name>/        companions you added (optional)
/data/banana/peanuts.conf               settings; per game in /data/banana/switch-per-game-*.conf
/data/banana/logs/peanuts-native/       preparation and menu logs; games/<game>/ for the game's own
```

`<game>` is the file's name without `.nup`, so renaming a game leaves its save under the old name.

## The image and the build kits

The image holds what upstream's Android app carries, in `/usr/share/peanuts-native`: the host, the preparation tools,
Python and the profiles. A game's shader tables come in its build kit, which its first preparation downloads from
upstream's GitHub release (a few MB, checked against `kits.tsv`, then kept). `kits.tsv` is the manifest of the Android
app of the same Peanuts version: take the new one when the pinned source moves. Android also fetches newer signed
manifests and asks before its first download; this port does neither.

For development, `PEANUTS_RUNTIME` names a runtime on the card instead; the card is exFAT, so it holds no links.

A custom profile replaces the built-in one, to run an update it does not list or to change settings. Copy the folder
from `runtime/tools/games/<title>/` and edit `game.tsv`. Tables only (no `.py` or links); `title_id` and `program_id`
must match the folder, and `build` rows must give the game's real build IDs. Nothing says an unlisted title will run.
Saves are shared with the built-in profile, so back them up first.

## Companions

The image carries none: upstream's releases have no `linux-aarch64` module yet. After `make rgdds` (for its cross
compiler; `BANANA_SDK` names another), build them on a PC:

```sh
bash buildroot/package/peanuts-native/build-companion.sh            # all, or name some
```

| Name | Game version needed |
|---|---|
| `brilliant-diamond`, `shining-pearl`, `luminescent-platinum` | 1.3.0 |
| `sword`, `shield` | 1.3.2 |
| `legends-arceus` (English text only) | 1.1.1 |
| `legends-za` | 2.0.2 |

They come from [eden-duo-companions](https://github.com/igawa6/eden-duo-companions). Copy the folders in
`output/peanuts-native/companions/` to the card's `peanuts/companions/` and start the game again. Some companions can
change the game from the bottom screen, so keep a copy of your save. A companion in `<title ID>-work/peanuts` beside
the game, or in `peanuts` beside the prepared pack, is used first.

## Building

`BR2_PACKAGE_PEANUTS_NATIVE=y` is set in `banana_rgdds_defconfig`, so `make rgdds` builds everything; there is no
step to run first. It needs an x86_64 PC (the .NET SDK).

`peanuts-native.mk` lists every download (Peanuts, its libraries, Python, the wheels, the .NET SDK and its NuGet
packages) and `peanuts-native.hash` their checksums; nothing is fetched after Buildroot's download step, so
`make peanuts-native-source-rgdds` is enough to build without a network later. `build-host.sh`, `build-runtime.sh`
and `build-translator.sh` are the package's build steps. They use Clang and lld, which Buildroot builds for this
(a long first build), and its Python 3.14 and CMake. The shader translator is compiled to a native library with
.NET NativeAOT.

Buildroot doesn't notice changes to the package's files: `make peanuts-native-dirclean-rgdds rgdds` rebuilds it. The
UI and the host share memory (`ipc.h`), so deploy them together.

A new Peanuts version needs the new commit in `peanuts-native.mk`, its NuGet packages (the build names a missing one),
the hashes, `kits.tsv` and patches that still apply.

## Tests

On a Debian/Ubuntu PC with `g++`, `make`, `patch`, `curl`, `xz-utils`, `libdrm-dev` and `libfreetype-dev`:

```sh
make -C buildroot/package/peanuts-native host test
sh buildroot/package/peanuts-native/tests/settings-test.sh "$PWD/ui/banana-ui"    # after make ui
sh system/tests/rgdds-shelf-test.sh
```

The menu's source is BananaDS's, as the `bananads` package builds it (the RG DDS build's folder). Without that build,
`MENU_SOURCE` names a checkout of the pinned commit with the same patches applied (CI's Peanuts step).
To preview the screens without a device:

```sh
output/peanuts-native/peanuts-ui-host --font ui/assets/rnds/fonts/PixelifySans-Regular.ttf \
    --smoke-menu output/peanuts-native/menu
```

On the device, `peanuts-ui --app <runtime> --vk-selftest 120`, started from BananaOS (not over SSH, while the menu
owns the screens), checks presentation on the top screen; see `logs/peanuts-native/vk-selftest.log`, where `no window
(dropped)` is a failure. `tests/media-test.c`, cross-compiled against the patched `shim_media.c` and FFmpeg, checks
the movie decoders.

## Patches

Against Peanuts Native `cd676cc6d68df43675f784ad2942ad8f6ce42a57`, the `*.patch` files here, which Buildroot applies
in order:

| Patch | What it does |
|---|---|
| 0001 | imports the Linux host ([peanuts-native#130](https://github.com/igawa6/peanuts-native/pull/130), by way of the ROCKNIX port) |
| 0002 | connects it to the native keyboard, companion and top-screen lease |
| 0003 | VMA-name constants the SDK's kernel headers lack |
| 0004 | keeps preparation work beside the cache, not beside the NUP |
| 0005 | reads shader tables from a separate clone |
| 0006 | turns the picture for the top panel's mounting |
| 0007 | reports audio-device failures and the real period |
| 0008 | menu sounds on the game's audio device |
| 0009 | companions from the card (`PN_COMPANION_ROOT`) |
| 0010 | companion runtime 26's `canvas_wide`, so 4:3 layouts fill the bottom screen |
| 0011 | H.264, HEVC and AAC through FFmpeg |
| 0012 | ZeroFG and LSFG frame generation on Linux |
| 0013 | mods already baked into a dump (Luminescent Platinum) |
| 0014 | rumble |
| 0015 | keeps the save's working copy out of the saves folder |
| 0016 | saves the shader cache in the background on pause, so the menu opens at once |

The dual-screen transport of [peanuts-native#2164](https://github.com/igawa6/peanuts-native/pull/2164) (gamescope and
Wayland) is not used: BananaOS leases the top screen to the game and draws the companion itself.

## Licensing

The port and Peanuts Native are GPL-3.0-or-later; `NOTICE` lists what else is used. **A binary release is not ready:**
the notices and corresponding source of every bundled dependency (wheels and NuGet packages included) are not yet
collected.
