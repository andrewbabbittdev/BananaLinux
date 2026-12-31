#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stage pinned preparation dependencies; never import a game or download anything."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

# Python wheels, downloaded and checked by peanuts-native.mk
WHEELS = (
    "capstone-5.0.9-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.whl",
    "lz4-4.4.5-cp314-cp314-manylinux2014_aarch64.manylinux_2_17_aarch64.manylinux_2_28_aarch64.whl",
)

TOOLS = (
    "LICENSE", "NOTICE", "release/release-titles.txt", "scripts/pack_android.py", "scripts/pack_dump.py",
    "scripts/dump_layout.py", "scripts/nsp_extract.py", "scripts/nup_meta.py", "scripts/log_digest.py",
    "scripts/packer_env.py", "packer/*.py", "packer/formats/*.py", "packer/rewriter_equiv/*", "packer/sdk_patches.tsv",
    "packer/*.lock", "packer/vk_android_same.tsv", "packer/dmsh_chain_same.tsv", "packer/dmsh_xlate/Program.cs",
    "packer/dmsh_xlate/*.csproj", "packer/dmsh_xlate_android/*.cs", "packer/dmsh_xlate_android/*.csproj",
    "packer/vk_android_spv_native/spvn.c", "packer/rwspin_native/rwspin.c", "games/*.py", "games/*/patches.py",
    "engine/gfx/nvn/*.h", "engine/peanuts/profile/mod_memory.tsv", "engine/peanuts/profile/gen_runtime_profile.py",
    "engine/peanuts/nsp_romfs.py", "engine/peanuts/reuse/*.py", "engine/peanuts/reuse/equiv.tsv",
    "engine/peanuts/mods/*.py", "peanuts-docs/reference/env_switches.tsv",
    "peanuts-docs/reference/env_gates_retired.tsv", "third_party/ryujinx/LICENSE.txt",
    "third_party/ryujinx/src/**/*.cs", "third_party/ryujinx/src/**/*.csproj",
)

# What the preparation's native libraries are built from
PACK_SOURCES = (
    "packer/dmsh_xlate", "packer/dmsh_xlate_android", "third_party/ryujinx", "packer/rwspin_native",
    "packer/vk_android_spv_native", "third_party/zstd-zbic", "third_party/ooz",
)
SPIRV_TOOLS = "b707790a898e44038547df54580022fc1cf89c3d"


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def copy_tree(source, destination):
    shutil.copytree(source, destination, dirs_exist_ok=True, symlinks=False,
                    ignore=shutil.ignore_patterns("__pycache__", "*.pyc"))


def tree_digest(root):
    value = hashlib.sha256()
    for path in sorted(root.rglob("*")):
        if path.is_file() and "__pycache__" not in path.parts:
            value.update(path.relative_to(root).as_posix().encode() + b"\0")
            value.update(bytes.fromhex(digest(path)))
    return value.hexdigest()


def validate_paths(root):
    seen = {}
    for path in root.rglob("*"):
        name = path.relative_to(root).as_posix()
        key = name.casefold()
        if key in seen and seen[key] != name:
            raise ValueError(f"Case-insensitive path collision: {seen[key]} and {name}")
        seen[key] = name


def stage_tools(source, tools, titles):
    """What upstream's Android APK carries in tools.zip (app/build.gradle nxPackTools); a game's shader tables come
    with its build kit (prepare.py)."""
    shutil.rmtree(tools, ignore_errors=True)
    for pattern in TOOLS + tuple(f"games/{title}/game.tsv" for title in titles):
        for path in source.glob(pattern):
            name = path.relative_to(source)
            if path.is_file() and not {"bin", "obj", "__pycache__"}.intersection(name.parts) and \
                    path.name != "thread_cuts.py":
                target = tools / name
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, target)


def stage_entrypoints(app):
    for name in ("prepare.py", "launch.py"):
        shutil.copy2(Path(__file__).with_name(name), app / name)
    for name in ("launch.sh", "Peanuts Native.sh"):
        (app / name).unlink(missing_ok=True)


def runtime_manifest(source, app, assets):
    # What goes into a game pack. Another value rebuilds every game, so the sources and not the built libraries,
    # which differ from build to build (libpython says when it was built).
    return {
        "source": (app / "SOURCE").read_text().strip(),
        "assets": [{"name": path.name, "sha256": digest(path)} for path in assets],
        "tools": tree_digest(app / "runtime" / "tools"), "profiles": tree_digest(app / "profiles"),
        "native": {name: tree_digest(source / name) for name in PACK_SOURCES},
        "spirv-tools": SPIRV_TOOLS,
        "prepare": digest(app / "prepare.py"),
        "kits": digest(app / "kits.tsv"),
        "python": "3.14.7",
    }


def stage(source, app, downloads, python, native, strip):
    assets = [downloads / name for name in WHEELS]
    stage_entrypoints(app)
    runtime = app / "runtime"
    packages = runtime / "python"
    packages.mkdir(parents=True, exist_ok=True)
    for wheel in assets:
        with zipfile.ZipFile(wheel) as archive:
            for name in archive.namelist():
                if not (packages / name).resolve().is_relative_to(packages.resolve()):
                    raise ValueError(f"Wheel path escapes package: {name}")
            archive.extractall(packages)
    for name in ("nxaes", "nxyaz0"):
        shutil.copy2(native / f"_{name}.so", packages)

    cpython = runtime / "cpython"
    library = cpython / "lib" / "python3.14"
    copy_tree(python / "lib" / "python3.14", library)
    # What running the packer doesn't use: standard-library applications, tests and help texts, and config-*
    # (the static libpython and Makefile for building C programs against Python, 70 MB).
    for directory in [library / name for name in ("test", "idlelib", "tkinter", "turtledemo", "ensurepip",
                                                  "pydoc_data")] + list(library.glob("config-*")):
        if directory.exists():
            shutil.rmtree(directory)
    (cpython / "bin").mkdir(parents=True, exist_ok=True)
    shutil.copy2(python / "bin" / "python3.14", cpython / "bin" / "python3.14")
    for name in ("python3", "python3.14"):
        target = app / "bin" / name
        shutil.copy2(Path(__file__).with_name("python3.sh"), target)
        target.chmod(0o755)
    shutil.copy2(python / "lib" / "libpython3.14.so.1.0", app / "lib" / "libpython3.14.so.1.0")

    tools = runtime / "tools"
    titles = (source / "release" / "release-titles.txt").read_text().split()
    stage_tools(source, tools, titles)
    shutil.copy2(Path(__file__).with_name("kits.tsv"), app)
    profiles = app / "profiles"
    profiles.mkdir(exist_ok=True)
    generator = source / "engine" / "peanuts" / "profile" / "gen_runtime_profile.py"
    for title in titles:
        for mode, suffix in (("profile", "profile.bin"), ("seed", "seed")):
            subprocess.run([sys.executable, str(generator), mode, title, str(profiles / f"{title}.{suffix}")],
                           check=True, cwd=source)
    shutil.copy2(source / "third_party" / "fonts" / "OFL.txt", app / "fonts")
    shutil.copy2(source / "third_party" / "fonts" / "NotoSans-Regular-subset.ttf", app / "fonts" / "standard.ttf")
    notices = app / "licenses"
    notices.mkdir(exist_ok=True)
    dependencies = python.parent / "dependency-source"
    for directory, name in (
            ("Python-3.14.7", "Python"),
            ("zstd-1.5.7", "Zstandard"),
            ("SPIRV-Tools-" + SPIRV_TOOLS, "SPIRV-Tools"),
            ("SPIRV-Headers-29981f65241605e08b0ede4cfeb999fe3b723c6a", "SPIRV-Headers")):
        shutil.copy2(dependencies / directory / "LICENSE", notices / f"{name}-LICENSE")
    for path in app.rglob("*"):
        if path.is_file():
            with path.open("rb") as file:
                elf = file.read(4) == b"\x7fELF"
            if elf:
                subprocess.run([str(strip), "--strip-unneeded", str(path)], check=True)
    manifest = runtime_manifest(source, app, assets)
    (app / "runtime-manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    fingerprint = hashlib.sha256(json.dumps(manifest, sort_keys=True).encode()).hexdigest()
    (app / "runtime.sha256").write_text(fingerprint + "\n")
    validate_paths(app)


if __name__ == "__main__":
    stage(*(Path(value).resolve() for value in sys.argv[1:]))
