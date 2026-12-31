#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Replace the launcher with the Linux host; never execute settings as shell code."""
import argparse
import fcntl
import json
import os
from pathlib import Path
import re
import sys
import time

# What lasts only until a restart (tmpfs).
RUN = Path("/run/banana/peanuts-native")


def stage_dlc(directory, dlc):
    directory.mkdir(parents=True, exist_ok=True)
    for name, _path in dlc:
        if not re.fullmatch(r"-?\d+\.nup", name):
            raise ValueError("Invalid DLC index.")
    for old in directory.iterdir():
        if old.is_symlink() and re.fullmatch(r"-?\d+\.nup", old.name):
            old.unlink()
    for name, path in dlc:
        (directory / name).symlink_to(path)


def fps_lock_rows(profile):
    result = []
    for line in profile.read_text(encoding="utf-8").splitlines():
        fields = line.split("\t")
        if fields[0] != "fps_lock":
            continue
        if (len(fields) != 7 or not re.fullmatch(r"[0-9a-f]{32}", fields[1])
                or any(not value or "," in value or ";" in value for value in fields[1:])):
            raise ValueError("Invalid engine frame-limit row in the game profile.")
        result.append(",".join(fields[1:]))
    return ";".join(result)


# BananaOS's languages as the console's; one the console doesn't have (Finnish) reads as English.
CONSOLE_LANGUAGES = {
    "de": "de", "es": "es", "it": "it", "pt-br": "pt-BR", "ru": "ru", "zh-cn": "zh-Hans", "zh-hant": "zh-Hant",
}
LANGUAGES = ("en-US", "en-GB", "ja", "fr", "fr-CA", "de", "it", "es", "es-419", "nl", "pt", "pt-BR", "ru", "ko",
             "zh-Hans", "zh-Hant", "pl", "th")


def console_language(settings, choice):
    if choice != "default":
        return choice
    language = "en"
    path = settings / "settings.conf"
    if path.exists():
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            name, separator, value = line.partition("=")
            if separator and name.strip() == "language":
                language = value.strip()
    return CONSOLE_LANGUAGES.get(language, "en-US")


def setting_env(settings, options):
    """The host's switches for the choices that don't depend on the game's profile. An absent name is the default."""
    env = {"DM_LANG": console_language(settings, options["lang"])}
    if options["scale"] != "1":
        env["DM_RES_SCALE"] = options["scale"]
    if options["crt"] != "0":
        env["DM_VK_CRT"] = options["crt"]
    if options["learn"] == "on":
        env["PN_SHADERWATCH"] = "1"
    if options["rumble"] == "off":
        env["DM_RUMBLE"] = "0"
    if options["hold60"] == "on":
        env["DM_FPS_HOLD60"] = "1"
    if options["framegen"] == "lsfg":
        # The user's own file from Lossless Scaling, in the card's bios folder; never swapped for ZeroFG.
        dll = settings.parent / "bios" / "Lossless.dll"
        if not dll.is_file():
            raise ValueError("LSFG needs your own Lossless.dll in the card's bios folder. Add it, or choose ZeroFG.")
        env.update(DM_LSFG_DLL=str(dll), DM_LSFG_FLOW=options["flow"])
    return env


def game_options(settings, game):
    key = "switch/" + game
    if "\n" in key or "\r" in key:
        raise ValueError("The game filename cannot contain a line break.")
    choices = {
        "fps": ("profile", "30", "60"),
        "mode": ("auto", "profile", "handheld", "docked"),
        "fit": ("fit", "fill", "full"),
        "panel": ("companion", "panel", "off"),
        "framegen": ("off", "on", "lsfg"),  # "on" is ZeroFG
        "flow": ("50", "25", "75", "100"),
        "hold60": ("off", "on"),
        "pause": ("off", "on"),
        "scale": ("1", "0.5", "0.75", "1.25", "1.5", "2"),
        "crt": ("0", "1", "2", "3", "4", "5"),
        "lang": ("default", *LANGUAGES),
        "learn": ("on", "off"),
        "rumble": ("on", "off"),
    }
    result = {name: values[0] for name, values in choices.items()}
    system = settings / "peanuts.conf"
    if system.exists():
        for line in system.read_text(encoding="utf-8").splitlines():
            if line.lstrip().startswith("#") or "=" not in line:
                continue
            name, value = (field.strip() for field in line.split("=", 1))
            if name.startswith("peanuts_") and name[8:] in result:
                result[name[8:]] = value
    for name, values in choices.items():
        path = settings / f"switch-per-game-{name}.conf"
        if path.exists():
            for line in path.read_text(encoding="utf-8").splitlines():
                if line.startswith("#") or " = " not in line:
                    continue
                entry, value = line.rsplit(" = ", 1)
                if entry == key:
                    result[name] = value.strip()
        if result[name] not in values:
            raise ValueError(f"Invalid Peanuts {name} setting: {result[name]}")
    return result


def framegen_options(profile, pack, options):
    # Frame generation shows 60 from 30; a game already at 60 leaves it no refresh to fill. So a "Profile" rate
    # becomes a 30 FPS cap, in games that have one; a chosen rate stays.
    if options.get("framegen", "off") == "off":
        return profile_options(profile, pack, options)
    env = None
    if options["fps"] == "profile":
        try:
            env = profile_options(profile, pack, {**options, "fps": "30"})
        except ValueError:
            pass
    if env is None:
        env = profile_options(profile, pack, options)
    backend = "lsfg" if options["framegen"] == "lsfg" else "zerofg"
    env.update(DM_LSFG="1", DM_FG_BACKEND=backend, DM_LSFG_TARGET="60")
    return env


def profile_options(profile, pack, options):
    # The ROCKNIX launcher checks timing support before changing the game's rate.
    rows = {}
    for line in profile.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            name, *fields = line.split("\t")
            rows.setdefault(name, []).append(fields)

    def first(name, default=""):
        values = rows.get(name, [])
        if not values:
            return default
        if len(values) != 1 or len(values[0]) != 1:
            raise ValueError(f"Invalid {name} in game profile.")
        return values[0][0]

    def serialized(names, count):
        result = []
        for name in names:
            for fields in rows.get(name, []):
                if (len(fields) != count or not re.fullmatch(r"[0-9a-f]{32}", fields[0])
                        or any(not value or "," in value or ";" in value for value in fields)):
                    raise ValueError(f"Invalid {name} in game profile.")
                result.append(fields)
        return result

    env = {}
    mode = options["mode"]
    if mode == "auto":
        # A handheld runs handheld, unless the game's resolution is what picks its console mode.
        mode = "profile" if rows.get("graphics_scale") and not rows.get("window_fn") else "handheld"
    if mode != "profile":
        if mode == "docked" and first("op_mode") == "handheld" and first("screen_mode_free") != "1":
            raise ValueError("This game requires handheld mode.")
        if rows.get("graphics_scale") and not rows.get("window_fn"):
            raise ValueError("This game's resolution controls its console mode.")
        env["DM_OPMODE"] = "0" if mode == "handheld" else "1"

    def main_build():
        builds = []
        for line in (pack / "pack.tsv").read_text(encoding="utf-8").splitlines():
            fields = line.split("\t")
            if len(fields) == 2 and fields[0] == "build" and fields[1].startswith("main="):
                builds.append(fields[1][5:])
        if len(builds) != 1 or not re.fullmatch(r"[0-9a-f]{32}", builds[0]):
            raise ValueError("Cannot determine the game's main build.")
        return builds[0]

    join = lambda entries: ";".join(",".join(item) for item in entries)
    # Fill has the game draw the top screen's shape. Without rows for this build the picture stays 16:9,
    # as showing it 5:3 would only squash it.
    if options.get("fit") == "fill" and rows.get("aspect_plan"):
        build = main_build()
        aspect = [item for item in serialized(("aspect_plan",), 4) if item[0] == build]
        if aspect:
            env.update(DM_ASPECT_PLAN=join(aspect), DM_VK_PICTURE_ASPECT="5:3")
    if options["fps"] == "profile":
        return env

    build = main_build()
    rate = int(options["fps"])
    locks = serialized(("fps_lock",), 6)
    memory = serialized(("fpslocker", "fps_memory"), 5)
    plan = serialized(("fpslocker_plan", "fps_plan"), 4)
    if plan:
        if not any(item[0] == build for item in plan):
            raise ValueError("This game build has no matching frame-rate timing plan.")
        env["DM_FPSLOCKER_PLAN"] = join(plan)
    modes = set()
    if first("fps_modes"):
        modes = {int(value) for value in first("fps_modes").split(",")}
        if not modes <= {15, 20, 30, 40, 45, 60, 90, 120} or 60 not in modes:
            raise ValueError("Invalid fps_modes in game profile.")
    if any(len(item) >= 3 and item[2] == f"{rate}fps" for item in rows.get("variant", [])):
        raise ValueError(f"{rate} FPS requires a game variant not supported by this launcher.")
    fixups = set()
    fixup_file = pack / "main.fixups.tsv"
    if fixup_file.is_file():
        for line in fixup_file.read_text(encoding="utf-8").splitlines():
            if line.startswith("#"):
                words = line[1:].split()
                if len(words) >= 2:
                    fixups.add(words[0].upper())
    decoupled = bool(rows.get("fps_decouple"))
    elapsed = first("fps_step_elapsed") == "1"
    limited = (decoupled or first("fps_limit", "0") != "0"
               or first("fps_limit_present") == "1" or first("fps_owned_default") == "1")
    if limited:
        minimum = int(first("fps_limit_min", "20"))
        maximum = 60 if decoupled else int(first("fps_limit_max", "60"))
        steps = (bool(rows.get("fps_steps")) or "FPS_STATE_OFF" in fixups) and not elapsed
        steps = (steps and not any(item[1] == "time_ratio_f32" for item in memory)
                 and not any(item[1:4] == ["clock", "-", "1"] for item in plan))
        allowed = modes or ({20, 30, 60} if steps or any(item[1] == "vsync_u32" for item in memory)
                            else {value for value in (30, 60) if minimum <= value <= maximum})
        if rate not in allowed:
            raise ValueError(f"{rate} FPS is not supported by this game's profile.")
        env.update(DM_FPSLOCKER_OWNED="0", DM_FPS_LIMIT=str(rate))
        if memory:
            env["DM_FPSLOCKER"] = join(memory)
        if memory or plan:
            env["DM_FPSLOCKER_INTERVAL"] = "1"
        if decoupled:
            env.update(DM_PRESENT_INTERVAL="display", DM_PRESENT_HZ="60", DM_FPS_TARGET="0")
        else:
            if modes and not memory and not plan:
                env["DM_FPS_TARGET"] = "30" if rate == 30 else "60"
            if maximum > 60 or first("fps_limit_present") == "1" and first("fps_limit", "0") == "0":
                env.update(DM_PRESENT_HZ="60", DM_VSYNC_HZ="60")
                if not elapsed:
                    env["DM_FPS_TARGET"] = "0"
                if elapsed or first("fps_limit", "0") == "0":
                    env["DM_PRESENT_INTERVAL"] = "display"
        if elapsed:
            env["DM_FPS_ELAPSED_STEP"] = "1"
    else:
        allowed = set()
        vsync = {"vsyncs_i32", "min_vsyncs_i32", "extra_vsyncs_u8", "interval_i32", "interval_mode_u32", "ticks_u32"}
        for item in locks:
            if item[0] == build:
                allowed |= {15, 20, 30, 60} if item[1] in vsync else {15, 20, 30, 40, 45, 60}
        if "FPS_TARGET_PTR" in fixups:
            allowed |= {15, 20, 30, 40, 45, 60}
        if fixups & {"UE_CVAR:T.MAXFPS", "UE_CVAR:PROJECT.FRAMERATELIMIT", "UE_CVAR:RHI.SYNCINTERVAL", "UE_CVAR:NVN.SYNCINTERVAL"}:
            allowed |= {15, 20, 30, 60}
        if modes:
            allowed &= modes
        if rate not in allowed:
            raise ValueError(f"{rate} FPS is not supported by this game build.")
        env["DM_FPS_TARGET"] = str(rate)
    return env


def launch(app, data, result):
    launch = json.loads(result.read_text(encoding="utf-8"))
    title = launch["title"]
    if not re.fullmatch(r"01[0-9A-F]{14}", title):
        raise ValueError("Invalid prepared title.")
    profile = Path(launch["game_profile"])
    locks = fps_lock_rows(profile)
    # data is Peanuts' folder on the card; saves, logs and settings are where BananaOS keeps every system's.
    card = data.parent
    settings = card / "banana"
    nup = Path(launch["romfs"].rsplit(":", 1)[0])
    options = game_options(settings, nup.name)
    overrides = framegen_options(profile, Path(launch["pack"]), options)
    home = data / "cache/games" / nup.stem
    save = card / "saves/switch" / nup.stem
    logs = settings / "logs/peanuts-native/games" / nup.stem
    RUN.mkdir(parents=True, exist_ok=True)
    lock = os.open(RUN / f"{title}.running", os.O_CREAT | os.O_RDWR, 0o600)
    fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    os.set_inheritable(lock, True)
    env = dict(os.environ)
    for folder in (save, logs, data / "companions", *(home / name for name in ("temp", "root", "home", "tmp", "cache"))):
        folder.mkdir(parents=True, exist_ok=True)
    # The card is exFAT: links live on tmpfs, never beside the user's saves or NUP.
    aoc = RUN / title / "aoc"
    stage_dlc(aoc, launch["dlc"])
    env.update(
        DM_PROFILE_PATH=launch["profile"], DM_PROFILE_SEED=launch["seed"], DM_ROMFS=launch["romfs"],
        DM_SAVE=str(save), DM_SAVE_WORK=str(home), DM_TEMP=str(home / "temp"), DM_ROOT=str(home / "root"),
        DM_AOC_DIR=str(aoc), HOME=str(home / "home"), TMPDIR=str(home / "tmp"),
        XDG_CACHE_HOME=str(home / "cache"), DM_FONT_DIR=str(app / "fonts"),
        DM_LSFG="0", DM_FPSLOCKER_OWNED="1", DM_PRESENT_INTERVAL="game",
        DM_VK_STRETCH="0", SDL_VIDEODRIVER="kmsdrm", SDL_AUDIODRIVER="alsa",
        SDL_KMSDRM_DEVICE_INDEX="1", SDL_AUDIO_DEVICE_SAMPLE_FRAMES="2048",
        DM_FPS_LOCK_ROWS=locks,
        PN_COMPANION_ROOT=str(data / "companions"),
    )
    env.pop("DM_FPS_TARGET", None)
    env.pop("DM_OPMODE", None)
    env.pop("DM_ASPECT_PLAN", None)
    env.pop("DM_VK_PICTURE_ASPECT", None)
    env.pop("DM_FG_BACKEND", None)
    env.pop("DM_LSFG_TARGET", None)
    for name in ("DM_RES_SCALE", "DM_VK_CRT", "DM_RUMBLE", "PN_SHADERWATCH", "DM_FPS_HOLD60", "DM_LSFG_DLL",
                 "DM_LSFG_FLOW"):
        env.pop(name, None)
    env.update(overrides)
    env.update(setting_env(settings, options))
    env["DM_VK_STRETCH"] = "1" if options["fit"] == "full" else "0"
    log = logs / f"{time.time_ns()}.log"
    fd = os.open(log, os.O_CREAT | os.O_WRONLY | os.O_EXCL, 0o600)
    os.dup2(fd, 1)
    os.dup2(fd, 2)
    os.close(fd)
    os.chdir(launch["pack"])
    host = app / "bin/nxhost_generic"
    os.execve(host, [str(host), launch["pack"]], env)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("result", type=Path)
    args = parser.parse_args()
    try:
        launch(args.app.resolve(), args.data.resolve(), args.result)
    except (OSError, ValueError, KeyError) as error:
        print(f"Peanuts Native: {error}", file=sys.stderr)
        sys.exit(2)
