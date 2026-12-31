#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Prepare a user's NUP in the app's cache; stdout is a bounded JSON-lines UI protocol."""
import argparse
import ctypes
import errno
import functools
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import signal
import stat
import subprocess
import sys
import time
import zipfile
import fcntl


class Cancelled(Exception):
    pass


def emit(kind, **fields):
    print(json.dumps({"type": kind, **fields}, ensure_ascii=False), flush=True)


def rows(path):
    result = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if line and not line.startswith("#"):
            parts = line.split("\t")
            if len(parts) > 1:
                result.setdefault(parts[0], []).append(parts[1:])
    return result


def first(meta, key):
    return meta.get(key, [[""]])[0][0]


def custom_profile(folder):
    """The user's own profile for a title, which replaces the built-in one. Tables only: nothing in it is run."""
    if not folder.is_dir():
        return {}
    files = {}
    for path in sorted(folder.iterdir()):
        if path.is_symlink() or path.suffix.lower() == ".py":
            raise ValueError(f"A custom profile holds tables only; remove {path.name}.")
        if path.suffix == ".tsv" and path.is_file():
            files[path.name] = path.read_bytes()
    if "game.tsv" not in files:
        raise ValueError(f"The custom profile {folder.name} has no game.tsv.")
    meta = rows(folder / "game.tsv")
    if (first(meta, "title_id"), first(meta, "program_id")) != (folder.name, folder.name):
        raise ValueError(f"The custom profile's title_id and program_id must be {folder.name}.")
    return files


def check_build_ids(meta, exe, version):
    """A custom profile's addresses are only right for the exact program it names."""
    modules = first(meta, "modules").split()
    build = next((p for p in meta.get("build", []) if p and p[0] == f"v{version}"), [])
    expected = dict(field.split("=", 1) for field in build if "=" in field)
    if "main" not in modules or "sdk" not in modules:
        raise ValueError("The custom profile's modules must include main and sdk.")
    for module in modules:
        if not re.fullmatch(r"main|sdk|subsdk[0-9]+", module):
            raise ValueError(f"The custom profile names an unknown module: {module}")
        if module not in expected:
            if module in ("main", "sdk") or (exe / module).is_file():
                raise ValueError(f"The custom profile's v{version} build row has no {module} ID.")
            continue
        with (exe / module).open("rb") as f:
            head = f.read(0x60)
        if head[:4] != b"NSO0" or head[0x40:0x50].hex() != expected[module]:
            raise ValueError(f"The custom profile is for a different build of {module}.")


def identity(path, revision, runtime=""):
    s = path.stat()
    # The NUP's superblock holds its table of contents' SHA-256: other contents under the same name, size and
    # time get another key, without reading gigabytes at every start.
    with path.open("rb") as stream:
        superblock = stream.read(0x80).hex()
    return hashlib.sha256(json.dumps(
        [str(path.resolve()), s.st_size, s.st_mtime_ns, superblock, revision, runtime], ensure_ascii=False
    ).encode()).hexdigest()


def valid_pack(pack, title, version, revision):
    try:
        meta = rows(pack / "pack.tsv")
        if (first(meta, "format"), first(meta, "target"), first(meta, "title_id"),
                first(meta, "version"), first(meta, "packer")) != (
                "1", "android", title, str(version), revision[:12]):
            return False
        modules = first(meta, "modules").split()
        if not modules or any(not re.fullmatch(r"[A-Za-z0-9_-]+", m) for m in modules):
            return False
        for module in modules:
            for suffix in (".patched.bin", ".android.key"):
                p = pack / (module + suffix)
                if not p.is_file() or p.stat().st_size == 0:
                    return False
        shader = first(meta, "shaders")
        if not shader:
            return False
        p = (pack / shader).resolve()
        return p.is_relative_to(pack.resolve()) and p.is_file() and p.stat().st_size > 0
    except FileNotFoundError:
        return False


def atomic_json(path, value):
    temporary = path.with_name(path.name + ".tmp")
    with temporary.open("w", encoding="utf-8") as f:
        json.dump(value, f, ensure_ascii=False)
        f.write("\n")
        f.flush()
        os.fsync(f.fileno())
    temporary.replace(path)


def cache_ready(marker, pack, title, version, revision, runtime):
    try:
        if marker.stat().st_size > 4096:
            return False
        value = json.loads(marker.read_text(encoding="utf-8"))
    except (FileNotFoundError, json.JSONDecodeError, UnicodeDecodeError):
        return False
    return value == {"title": title, "version": version, "revision": revision, "runtime": runtime} and \
        valid_pack(pack, title, version, revision)


def descendants(pid):
    # The RG DDS kernel has no /proc/<pid>/task/<tid>/children interface.
    parents = {}
    for path in Path("/proc").glob("[0-9]*/stat"):
        try:
            fields = path.read_text().rsplit(")", 1)[1].split()
        except FileNotFoundError:
            continue
        parents.setdefault(int(fields[1]), []).append(int(path.parent.name))
    found = []
    pending = [pid]
    seen = {pid}
    while pending:
        for child in parents.get(pending.pop(), []):
            if child not in seen:
                seen.add(child)
                found.append(child)
                pending.append(child)
    return found


@functools.cache
def process_api():
    # The SDK's old kernel headers omit Python's pidfd APIs; the device's glibc has them.
    libc = ctypes.CDLL(None, use_errno=True)
    try:
        opening, sending = libc.pidfd_open, libc.pidfd_send_signal
    except AttributeError as error:
        raise RuntimeError("The runtime has no glibc process-handle APIs.") from error
    opening.argtypes, opening.restype = [ctypes.c_int, ctypes.c_uint], ctypes.c_int
    sending.argtypes, sending.restype = [ctypes.c_int, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint], ctypes.c_int
    return opening, sending


def process_identity(pid):
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return fields[19]


def process_handle(pid):
    before = process_identity(pid)
    opening, _sending = process_api()
    fd = opening(pid, 0)
    if fd < 0:
        raise OSError(ctypes.get_errno(), "Opening process handle", pid)
    keep = False
    try:
        keep = before == process_identity(pid)
    except FileNotFoundError:
        pass
    finally:
        if not keep:
            os.close(fd)
    return fd if keep else None


def send_process(fd, signum):
    _opening, sending = process_api()
    if sending(fd, signum, None, 0) < 0:
        error = ctypes.get_errno()
        if error != errno.ESRCH:
            raise OSError(error, "Signalling preparation process")


def stop_job(process):
    # The rewriter makes sessions of its own; stable handles also avoid signalling reused PIDs.
    handles = []
    try:
        for pid in [*descendants(process.pid), process.pid]:
            try:
                fd = process_handle(pid)
            except (FileNotFoundError, ProcessLookupError):
                continue
            if fd is not None:
                handles.append(fd)
        poll = select.poll()
        pending = set(handles)
        for fd in handles:
            poll.register(fd, select.POLLIN)
            send_process(fd, signal.SIGTERM)
        deadline = time.monotonic() + 2
        while pending and (left := deadline - time.monotonic()) > 0:
            for fd, _events in poll.poll(max(1, int(left * 1000))):
                pending.discard(fd)
                poll.unregister(fd)
        for fd in pending:
            send_process(fd, signal.SIGKILL)
        deadline = time.monotonic() + 2
        while pending and (left := deadline - time.monotonic()) > 0:
            for fd, _events in poll.poll(max(1, int(left * 1000))):
                pending.discard(fd)
                poll.unregister(fd)
        process.wait(timeout=2)
        if pending:
            raise RuntimeError("Preparation processes did not stop after cancellation.")
    finally:
        for fd in handles:
            os.close(fd)


def progress_message(line):
    if line.startswith("stage: "):
        return "phase", {"text": line[7:][:512]}
    # The code rewriter prints no "stage:" line, only "main: rewriting <path>".
    if re.match(r"^\s*\w+: rewriting ", line):
        return "phase", {"text": "rewriting the game's code"}
    match = re.match(r"^progress:?\s+(\d+)(?:\s*/\s*|\s+)(\d+)(?:\s+([a-z]+))?(?:\s|$)", line)
    if not match:
        match = re.match(r"^(\d+)\s*/\s*(\d+)(?:\s|$)", line)
    if match:
        done, total = int(match[1]), int(match[2])
        if 0 <= done <= total and total > 0:
            kind = match[3] if match.re.groups > 2 else None
            return "progress", {"done": done, "total": total, **({"what": kind} if kind else {})}
    return None


def run_job(args, env, logfile):
    process_api()
    with logfile.open("a", encoding="utf-8") as log:
        process = subprocess.Popen(args, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, errors="replace")
        try:
            for line in process.stdout:
                log.write(line)
                log.flush()
                line = line.strip()
                if message := progress_message(line):
                    kind, fields = message
                    emit(kind, **fields)
            code = process.wait()
            if code:
                raise RuntimeError(f"Preparation stopped (status {code}). The log is in {logfile.parent}")
        except BaseException:
            term = signal.signal(signal.SIGTERM, signal.SIG_IGN)
            interrupt = signal.signal(signal.SIGINT, signal.SIG_IGN)
            try:
                if process.returncode is None:
                    stop_job(process)
            finally:
                signal.signal(signal.SIGTERM, term)
                signal.signal(signal.SIGINT, interrupt)
            raise
        finally:
            process.stdout.close()


KITS_URL = "https://github.com/igawa6/peanuts-native/releases/download/kits-0.2/"


def kit_rows(app, title):
    """The pinned manifest's kits for a game and its other programs (title ID + 1 to 15), as upstream's app picks."""
    manifest = rows(app / "kits.tsv")
    wanted = {f"{int(title, 16) + n:016X}" for n in range(16)}
    return [(name, values[0]) for name, values in manifest.items() if name in wanted]


def file_digest(path):
    value = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            value.update(block)
    return value.hexdigest()


def fetch_kit(store, filename, size, sha256):
    path = store / filename
    if path.is_file() and file_digest(path) == sha256:
        return path
    emit("phase", text="Downloading build kit")
    store.mkdir(parents=True, exist_ok=True)
    partial = path.with_name(filename + ".partial")
    done = subprocess.run(["curl", "-fsSL", "--proto", "=https,file", "--proto-redir", "=https",
                           "--connect-timeout", "20", "--speed-limit", "1024", "--speed-time", "60",
                           "--max-filesize", size, "-o", str(partial),
                           os.environ.get("PEANUTS_KITS_URL", KITS_URL) + filename])
    if done.returncode or file_digest(partial) != sha256:
        partial.unlink(missing_ok=True)
        raise ValueError("Could not download this game's build kit. Check Wi-Fi and launch it again.")
    partial.replace(path)
    return path


def place_kit(kit, title, games):
    """A kit's tables go beside the game's profile; code only ever comes from the image."""
    prefix = f"dm/games/{title}/"
    with zipfile.ZipFile(kit) as archive:
        for name in archive.namelist():
            filename = name.removeprefix(prefix)
            if filename == name or filename in ("", ".", "..") or "/" in filename or \
                    filename.endswith((".py", ".pyc")):
                continue
            (games / title).mkdir(parents=True, exist_ok=True)
            (games / title / filename).write_bytes(archive.read(name))


def prepare(app, data, nup, result):
    nup = nup.resolve(strict=True)
    if nup.suffix.lower() != ".nup" or not stat.S_ISREG(nup.stat().st_mode):
        raise ValueError("Choose a regular .NUP file.")
    if nup.suffix != ".nup":
        # (the runtime's readers find a package by ".nup:" in its path, in that case only)
        raise ValueError("Rename the file so that it ends in .nup, in small letters.")
    revision = (app / "SOURCE").read_text().strip()
    if not re.fullmatch(r"[0-9a-f]{40}", revision):
        raise ValueError("The app's source revision is invalid.")
    runtime = (app / "runtime.sha256").read_text().strip()
    if not re.fullmatch(r"[0-9a-f]{64}", runtime):
        raise ValueError("The app's preparation-runtime fingerprint is invalid.")
    tools = app / "runtime/tools"
    sys.path.insert(0, str(tools / "scripts"))
    import pack_dump
    emit("phase", text="Checking the game")
    try:
        title_number, versions, dlc = pack_dump.scan(nup)
    except pack_dump.Error as error:
        raise ValueError(str(error)) from error
    title, version = f"{title_number:016X}", max(versions, default=0)
    if not re.fullmatch(r"01[0-9A-F]{14}", title):
        raise ValueError("This is not a supported Switch 1 game.")
    profile = app / "profiles" / f"{title}.profile.bin"
    seed = app / "profiles" / f"{title}.seed"
    folder = data / "profiles" / title
    custom = custom_profile(folder)
    if not custom and not (profile.is_file() and seed.is_file()):
        raise ValueError(f"No Peanuts profile for {title}.")
    game_profile = (folder if custom else tools / "games" / title) / "game.tsv"
    game = rows(game_profile)
    supported = {int(p[0][1:]): p for p in game.get("build", [])
                 if p and re.fullmatch(r"v[0-9]+", p[0])}
    if version not in supported:
        raise ValueError(f"This NUP's update v{version} is not supported by its profile.")
    signature = runtime
    if custom:
        digest = hashlib.sha256(b"".join(n.encode() + b"\0" + d + b"\0" for n, d in custom.items()))
        signature += digest.hexdigest()
    key = identity(nup, revision, signature)
    cache = data / "packs" / key
    cache.mkdir(parents=True, exist_ok=True)
    with (cache / ".lock").open("a") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise RuntimeError("This game is already being prepared.") from None
        pack = cache / f"{title}-work" / "android-pack"
        ready = cache / "ready.json"
        if custom:
            emit("phase", text="Using your custom profile")
            # The tools read a copy, so the files the pack is keyed on cannot change under them.
            snapshot = cache / "custom-profile" / title
            shutil.rmtree(snapshot, ignore_errors=True)
            snapshot.mkdir(parents=True)
            for name, content in custom.items():
                (snapshot / name).write_bytes(content)
            game_profile = snapshot / "game.tsv"
            profile, seed = pack / "profile.bin", pack / "profile.seed"
        if not cache_ready(ready, pack, title, version, revision, runtime):
            ready.unlink(missing_ok=True)
            kits = [(name, fetch_kit(data / "cache/kits", row[1], row[2], row[3]))
                    for name, row in kit_rows(app, title)]
            # the build reads a copy of the image's tools with the kits' tables in it
            work = cache / "tools"
            shutil.rmtree(work, ignore_errors=True)
            shutil.copytree(tools, work)
            for name, kit in kits:
                place_kit(kit, name, work / "games")
            emit("phase", text="Building code and shaders")
            logdir = data.parent / "banana/logs/peanuts-native"
            logdir.mkdir(parents=True, exist_ok=True)
            logfile = logdir / f"prepare-{title}-{time.time_ns()}.log"
            for name in ("tmp", "cache"):
                (cache / name).mkdir(exist_ok=True)
            env = dict(os.environ)
            env.update(
                PYTHONPATH=str(app / "runtime/python"), PYTHONDONTWRITEBYTECODE="1",
                XLATE=str(app / "lib/libdmsh_xlate.so"),
                SPIRV_VAL=str(app / "lib/libSPIRV-Tools-shared.so"),
                DM_REWRITE_NATIVE=str(app / "lib/libdmsh_rwspin.so"),
                DMSH_VK_SPVN=str(app / "lib/libdmsh_spvn.so"),
                DM_ZBIC_LIB=str(app / "lib/libzbicdec.so"),
                DM_OODLE_OOZ=str(app / "bin/unoodle"),
                DM_PACKER_COMMIT=revision[:12], DM_SPLIT_DIRECT="1", DMSH_VK_ZSTD_LEVEL="3",
                TMPDIR=str(cache / "tmp"), XDG_CACHE_HOME=str(cache / "cache"),
            )
            env.pop("DM_GAMES_DIR", None)
            env.pop("DM_GAMES_FIRST", None)
            if custom:
                env.update(DM_GAMES_DIR=str(snapshot.parent), DM_GAMES_FIRST="1")
                exe = pack_dump.version_part(nup, versions, version, "exefs")
                # exe is a path inside the NUP; wrapping it in pathlib.Path would lose that.
                check_build_ids(rows(game_profile), exe, version)
            run_job([sys.executable, str(work / "scripts/pack_android.py"), str(nup),
                     "--version", str(version), "--out", str(pack), "-j", "2", "-J", "2",
                     "--made-by", "BananaOS Peanuts Native"], env, logfile)
            if custom:
                generator = str(work / "engine/peanuts/profile/gen_runtime_profile.py")
                for mode, output in (("profile", profile), ("seed", seed)):
                    run_job([sys.executable, generator, mode, title, str(output)], env, logfile)
            if identity(nup, revision, signature) != key:
                raise RuntimeError("The NUP changed during preparation; launch it again.")
            if not valid_pack(pack, title, version, revision):
                raise RuntimeError(f"The build is incomplete. See {logfile}")
            os.sync()   # the build's files reach the card before the marker that says they are there
            shutil.rmtree(work, ignore_errors=True)
            atomic_json(ready, {"title": title, "version": version, "revision": revision, "runtime": runtime})
        else:
            emit("phase", text="Using the completed build")
        romfs = str(nup) + (f":update/{version}" if version else ":base")
        launch = {"title": title, "version": version, "pack": str(pack), "romfs": romfs,
                  "profile": str(profile), "seed": str(seed), "game_profile": str(game_profile),
                  "dlc": [[str(pack_dump.dlc_index(tid, title_number)) + ".nup", str(nup)]
                          for tid in sorted(dlc)]}
        atomic_json(result, launch)
        emit("ready", title=title)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--data", type=Path, required=True)
    parser.add_argument("--result", type=Path, required=True)
    parser.add_argument("nup", type=Path)
    args = parser.parse_args()
    def cancel(_signum, _frame):
        raise Cancelled()
    signal.signal(signal.SIGTERM, cancel)
    signal.signal(signal.SIGINT, cancel)
    try:
        prepare(args.app.resolve(), args.data.resolve(), args.nup, args.result)
    except Cancelled:
        emit("cancelled")
        return 130
    except (OSError, ValueError, RuntimeError, ImportError) as error:
        emit("error", text=str(error)[:1024])
        print(f"Peanuts Native: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
