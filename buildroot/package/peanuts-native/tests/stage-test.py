#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
from pathlib import Path
import sys
import tempfile
import subprocess
import unittest
from unittest import mock

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("stage", Path(__file__).resolve().parents[1] / "stage-runtime.py")
stage = importlib.util.module_from_spec(spec)
spec.loader.exec_module(stage)


class StageTests(unittest.TestCase):
    def test_native_entrypoints_replace_old_app_launchers_without_removing_other_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            app = Path(tmp)
            for name in ("launch.sh", "Peanuts Native.sh"):
                (app / name).write_text("old app")
            (app / "SOURCE").write_text("keep")
            stage.stage_entrypoints(app)
            self.assertEqual({path.name for path in app.iterdir()}, {"prepare.py", "launch.py", "SOURCE"})
            self.assertEqual((app / "SOURCE").read_text(), "keep")
            stage.stage_entrypoints(app)
            self.assertEqual((app / "launch.py").read_bytes(), Path(stage.__file__).with_name("launch.py").read_bytes())

    def test_tools_match_the_android_bundle_without_shader_tables(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, tools, title = Path(tmp) / "source", Path(tmp) / "tools", "0100000011D90000"
            wanted = {f"games/{title}/game.tsv", f"games/{title}/patches.py", "games/game.py", "packer/patch_nso.py",
                      "third_party/ryujinx/src/A/B.cs"}
            for name in wanted | {f"games/{title}/shader_map.tsv", "games/0100000000000001/game.tsv",
                                  "third_party/rust-vendor/lib.rs", "third_party/ryujinx/src/A/obj/C.cs"}:
                (source / name).parent.mkdir(parents=True, exist_ok=True)
                (source / name).write_text("x")
            stage.stage_tools(source, tools, [title])
            self.assertEqual({p.relative_to(tools).as_posix() for p in tools.rglob("*") if p.is_file()}, wanted)

    def test_card_paths_cannot_differ_only_by_case(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "runtime").mkdir()
            (root / "RUNTIME").write_text("fingerprint")
            with self.assertRaisesRegex(ValueError, "Case-insensitive path collision"):
                stage.validate_paths(root)

    def test_runtime_metadata_does_not_conflict_with_its_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "runtime").mkdir()
            (root / "runtime.sha256").write_text("fingerprint")
            stage.validate_paths(root)

    def test_only_what_goes_into_a_pack_changes_the_fingerprint(self):
        with tempfile.TemporaryDirectory() as tmp:
            source, app = Path(tmp) / "source", Path(tmp) / "app"
            files = [app / "SOURCE", app / "prepare.py", app / "kits.tsv", app / "runtime/tools/tool.py",
                     app / "profiles/a.seed", app / "lib/libpython.so", source / "third_party/ryujinx/a.cs"]
            for path in files:
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("first")
            first = stage.runtime_manifest(source, app, [])
            (app / "lib/libpython.so").write_text("built another day")
            self.assertEqual(stage.runtime_manifest(source, app, []), first)
            (source / "third_party/ryujinx/a.cs").write_text("patched translator")
            self.assertNotEqual(stage.runtime_manifest(source, app, []), first)

    def test_tool_content_or_path_changes_invalidate_fingerprint(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            tool = root / "tool.py"
            tool.write_text("first")
            first = stage.tree_digest(root)
            tool.write_text("second")
            self.assertNotEqual(first, stage.tree_digest(root))
            second = stage.tree_digest(root)
            tool.rename(root / "renamed.py")
            self.assertNotEqual(second, stage.tree_digest(root))


class PatchTests(unittest.TestCase):
    def test_no_patch_is_empty(self):
        # (0010 was once cut to nothing: every patch still "applied", without the change)
        for patch in sorted(Path(__file__).resolve().parents[1].glob("**/*.patch")):
            self.assertIn("\n+++ ", patch.read_text(errors="replace"), patch.name)


unittest.main()
