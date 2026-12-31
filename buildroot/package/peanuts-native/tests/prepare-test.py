#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import contextlib
import hashlib
import importlib.util
import io
import json
import os
import signal
from pathlib import Path
import sys
import subprocess
import tempfile
import time
import unittest
from unittest import mock
import zipfile

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("prepare", Path(__file__).resolve().parents[1] / "prepare.py")
prepare = importlib.util.module_from_spec(spec)
spec.loader.exec_module(prepare)


class PrepareTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        self.revision = "a" * 40
        self.title = "0100000011D90000"

    def tearDown(self):
        self.tmp.cleanup()

    def pack(self, shader="shaders.bin"):
        self.root.joinpath("pack.tsv").write_text(
            f"format\t1\ntarget\tandroid\ntitle_id\t{self.title}\nversion\t393216\n"
            f"packer\t{self.revision[:12]}\nmodules\tmain sdk\nshaders\t{shader}\n")
        for name in ("main.patched.bin", "main.android.key", "sdk.patched.bin", "sdk.android.key", "shaders.bin"):
            self.root.joinpath(name).write_bytes(b"data")

    def test_kit_is_checked_and_places_only_tables(self):
        served = self.root / "served"
        served.mkdir()
        with zipfile.ZipFile(served / "kit.zip", "w") as archive:
            archive.writestr(f"dm/games/{self.title}/shader_map.tsv", "table")
            archive.writestr(f"dm/games/{self.title}/patches.py", "code")
            archive.writestr(f"dm/games/{self.title}/../../escape", "x")
        data = (served / "kit.zip").read_bytes()
        row = ["kit.zip", str(len(data)), hashlib.sha256(data).hexdigest()]
        with mock.patch.dict(os.environ, PEANUTS_KITS_URL=served.as_uri() + "/"):
            with self.assertRaisesRegex(ValueError, "build kit"):
                prepare.fetch_kit(self.root / "bad", row[0], row[1], "0" * 64)
            self.assertEqual(list((self.root / "bad").iterdir()), [])
            kit = prepare.fetch_kit(self.root / "kits", *row)
        games = self.root / "games"
        prepare.place_kit(kit, self.title, games)
        self.assertEqual([p.relative_to(games).as_posix() for p in games.rglob("*") if p.is_file()],
                         [f"{self.title}/shader_map.tsv"])

    def test_complete_pack_requires_code_keys_and_shaders(self):
        self.pack()
        self.assertTrue(prepare.valid_pack(self.root, self.title, 393216, self.revision))
        (self.root / "main.android.key").unlink()
        self.assertFalse(prepare.valid_pack(self.root, self.title, 393216, self.revision))
        self.pack()
        (self.root / "shaders.bin").write_bytes(b"")
        self.assertFalse(prepare.valid_pack(self.root, self.title, 393216, self.revision))

    def test_pack_cannot_use_a_shader_outside_the_cache(self):
        self.pack("../outside.bin")
        self.assertFalse(prepare.valid_pack(self.root, self.title, 393216, self.revision))

    def test_input_or_tools_change_invalidates_cache(self):
        nup = self.root / "game.nup"
        nup.write_bytes(b"first")
        original = prepare.identity(nup, self.revision)
        times = (nup.stat().st_atime_ns, nup.stat().st_mtime_ns)
        nup.write_bytes(bytes(reversed(nup.read_bytes())))
        os.utime(nup, ns=times)
        self.assertNotEqual(original, prepare.identity(nup, self.revision))  # same name, size and time
        nup.write_bytes(b"second")
        self.assertNotEqual(original, prepare.identity(nup, self.revision))
        self.assertNotEqual(prepare.identity(nup, self.revision), prepare.identity(nup, "b" * 40))
        self.assertNotEqual(prepare.identity(nup, self.revision, "one"),
                            prepare.identity(nup, self.revision, "two"))

    def test_actual_upstream_progress_formats(self):
        self.assertEqual(prepare.progress_message("stage: reading the game's code"),
                         ("phase", {"text": "reading the game's code"}))
        for text in ("progress 42 1000 code", "progress 42/1000 code"):
            self.assertEqual(prepare.progress_message(text), ("progress", {"done": 42, "total": 1000, "what": "code"}))
        for text in ("42/1000 shaders", "progress: 42/1000"):
            self.assertEqual(prepare.progress_message(text), ("progress", {"done": 42, "total": 1000}))
        self.assertEqual(prepare.progress_message("main: rewriting /roms/A.nup:exefs/main"),
                         ("phase", {"text": "rewriting the game's code"}))
        for text in ("progress 1001 1000 code", "progress 1 0 code", "error: 42/1000 shaders"):
            self.assertIsNone(prepare.progress_message(text))

    def test_job_output_reaches_the_ui(self):
        script = "print('stage: translating'); print('progress 0 11160 translate'); print('main: rewriting x')"
        with mock.patch.object(prepare, "process_api"), contextlib.redirect_stdout(io.StringIO()) as out:
            prepare.run_job([sys.executable, "-c", script], dict(os.environ), self.root / "log")
        messages = [json.loads(line) for line in out.getvalue().splitlines()]
        self.assertEqual(messages[1], {"type": "progress", "done": 0, "total": 11160, "what": "translate"})
        self.assertEqual([m["type"] for m in messages], ["phase", "progress", "phase"])

    def test_wrong_game_update_or_revision_is_not_reused(self):
        self.pack()
        self.assertFalse(prepare.valid_pack(self.root, self.title, 0, self.revision))
        self.assertFalse(prepare.valid_pack(self.root, "0100000000010000", 393216, self.revision))
        self.assertFalse(prepare.valid_pack(self.root, self.title, 393216, "b" * 40))

    def test_ready_marker_must_match_the_completed_pack_and_runtime(self):
        self.pack()
        marker = self.root / "ready.json"
        value = {"title": self.title, "version": 393216, "revision": self.revision, "runtime": "runtime"}
        marker.write_text(json.dumps(value))
        self.assertTrue(prepare.cache_ready(marker, self.root, self.title, 393216, self.revision, "runtime"))
        self.assertFalse(prepare.cache_ready(marker, self.root, self.title, 393216, self.revision, "changed"))
        marker.write_text("{")
        self.assertFalse(prepare.cache_ready(marker, self.root, self.title, 393216, self.revision, "runtime"))

    def test_an_upper_case_nup_is_refused_before_any_work(self):
        game = self.root / "Game.NUP"
        game.write_bytes(b"x")
        with self.assertRaisesRegex(ValueError, "small letters"):
            prepare.prepare(self.root, self.root, game, self.root / "result")

    def test_custom_profile_takes_tables_only_for_its_own_title(self):
        folder = self.root / self.title
        self.assertEqual(prepare.custom_profile(folder), {})
        folder.mkdir()
        with self.assertRaisesRegex(ValueError, "no game.tsv"):
            prepare.custom_profile(folder)
        (folder / "game.tsv").write_text(f"title_id\t{self.title}\nprogram_id\t0100000000010000\n")
        with self.assertRaisesRegex(ValueError, "must be"):
            prepare.custom_profile(folder)
        (folder / "game.tsv").write_text(f"title_id\t{self.title}\nprogram_id\t{self.title}\n")
        (folder / "notes.md").write_text("ignored")
        self.assertEqual(list(prepare.custom_profile(folder)), ["game.tsv"])
        (folder / "patches.py").write_text("")
        with self.assertRaisesRegex(ValueError, "tables only"):
            prepare.custom_profile(folder)

    def test_custom_profile_must_name_the_programs_build_ids(self):
        ids = {"main": "1" * 32, "sdk": "2" * 32}
        for module, build in ids.items():
            (self.root / module).write_bytes(b"NSO0" + bytes(0x3c) + bytes.fromhex(build))
        meta = {"modules": [["main sdk"]], "build": [["v0", "1.0", *(f"{m}={b}" for m, b in ids.items())]]}
        prepare.check_build_ids(meta, self.root, 0)
        with self.assertRaisesRegex(ValueError, "no main ID"):
            prepare.check_build_ids(meta, self.root, 65536)
        (self.root / "main").write_bytes(b"NSO0" + bytes(0x5c))
        with self.assertRaisesRegex(ValueError, "different build"):
            prepare.check_build_ids(meta, self.root, 0)

    def test_cancellation_stops_a_child_that_has_its_own_session_and_ignores_term(self):
        child = "import signal,time; signal.signal(signal.SIGTERM,signal.SIG_IGN); print('ready',flush=True); time.sleep(60)"
        parent = ("import subprocess,sys,time; "
                  f"p=subprocess.Popen([sys.executable,'-c',{child!r}],stdout=subprocess.PIPE,start_new_session=True); "
                  "p.stdout.readline(); print(p.pid,flush=True); time.sleep(60)")
        process = subprocess.Popen([sys.executable, "-c", parent], stdout=subprocess.PIPE, text=True)
        try:
            pid = int(process.stdout.readline())
            started = time.monotonic()
            prepare.stop_job(process)
            self.assertIsNotNone(process.poll())
            try:
                state = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0]
            except (FileNotFoundError, ProcessLookupError):
                state = "Z"  # reaped, which is as stopped as a zombie
            self.assertEqual(state, "Z")
            self.assertLess(time.monotonic() - started, 5)
        finally:
            if process.poll() is None:
                prepare.stop_job(process)
            try:
                fd = prepare.process_handle(pid)
            except (FileNotFoundError, ProcessLookupError):
                fd = None
            if fd is not None:
                prepare.send_process(fd, signal.SIGKILL)
                os.close(fd)
            process.stdout.close()


unittest.main()
