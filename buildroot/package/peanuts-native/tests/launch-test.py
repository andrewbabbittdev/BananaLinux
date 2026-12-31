#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
import importlib.util
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("launch", Path(__file__).resolve().parents[1] / "launch.py")
launch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(launch)


class LaunchTests(unittest.TestCase):
    def test_options_inherit_and_match_full_filenames_with_last_entry_winning(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "peanuts.conf").write_text("peanuts_fps = 30\npeanuts_mode = handheld\n")
            game = "Pokémon = Diamond.NUP"
            (root / "switch-per-game-fps.conf").write_text(
                f"# settings\nswitch/Other.NUP = 30\nswitch/{game} = 30\nswitch/{game} = 60\n")
            self.assertEqual(launch.game_options(root, game), {
                "fps": "60", "mode": "handheld", "fit": "fit", "panel": "companion", "framegen": "off",
                "scale": "1", "crt": "0", "lang": "default", "learn": "on", "rumble": "on",
                "flow": "50", "hold60": "off", "pause": "off",
            })
            (root / "switch-per-game-fps.conf").write_text(f"switch/{game} = 120\n")
            with self.assertRaisesRegex(ValueError, "Invalid Peanuts fps"):
                launch.game_options(root, game)

    def test_setting_switches_and_console_language(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            options = launch.game_options(root, "Game.NUP")
            self.assertEqual(launch.setting_env(root, options), {"DM_LANG": "en-US", "PN_SHADERWATCH": "1"})
            (root / "settings.conf").write_text("language = zh-cn\n")
            options.update(scale="0.5", crt="4", learn="off", rumble="off")
            self.assertEqual(launch.setting_env(root, options), {
                "DM_LANG": "zh-Hans", "DM_RES_SCALE": "0.5", "DM_VK_CRT": "4", "DM_RUMBLE": "0",
            })
            options["lang"] = "ja"
            self.assertEqual(launch.setting_env(root, options)["DM_LANG"], "ja")
            options.update(hold60="on", framegen="lsfg", flow="75")
            with self.assertRaisesRegex(ValueError, "Lossless.dll"):
                launch.setting_env(root / "banana", options)
            settings = root / "banana"
            dll = root / "bios" / "Lossless.dll"
            dll.parent.mkdir()
            dll.write_bytes(b"MZ")
            env = launch.setting_env(settings, options)
            self.assertEqual((env["DM_LSFG_DLL"], env["DM_LSFG_FLOW"], env["DM_FPS_HOLD60"]), (str(dll), "75", "1"))

    def test_profile_restrictions_and_build_specific_frame_rate_support(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            profile = root / "game.tsv"
            build = "94ceae325c205c4b9d6f7235552f28fd"
            (root / "pack.tsv").write_text(f"build\tmain={build}\n")
            options = {"fps": "60", "mode": "profile"}
            profile.write_text(f"fps_lock\t{build}\tfps_i32\t@0x4afc868\t1\t0\tUnity targetFrameRate\n")
            self.assertEqual(launch.profile_options(profile, root, options)["DM_FPS_TARGET"], "60")
            profile.write_text("op_mode\thandheld\n")
            with self.assertRaisesRegex(ValueError, "requires handheld"):
                launch.profile_options(profile, root, {"fps": "profile", "mode": "docked"})
            profile.write_text("graphics_scale\t1,1.5\n")
            with self.assertRaisesRegex(ValueError, "resolution controls"):
                launch.profile_options(profile, root, {"fps": "profile", "mode": "handheld"})
            profile.write_text(f"fps_lock\t{'0' * 32}\tfps_i32\t@0x4afc868\t1\t0\tOther build\n")
            with self.assertRaisesRegex(ValueError, "not supported"):
                launch.profile_options(profile, root, options)
            profile.write_text("fps_limit\t60\nfps_limit_min\t45\n")
            with self.assertRaisesRegex(ValueError, "not supported"):
                launch.profile_options(profile, root, {"fps": "30", "mode": "profile"})
            self.assertEqual(launch.profile_options(profile, root, options)["DM_FPS_LIMIT"], "60")

    def test_auto_console_mode_is_handheld_unless_resolution_decides_it(self):
        with tempfile.TemporaryDirectory() as tmp:
            profile = Path(tmp) / "game.tsv"
            options = {"fps": "profile", "mode": "auto"}
            profile.write_text("name\tAny game\n")
            self.assertEqual(launch.profile_options(profile, Path(tmp), options), {"DM_OPMODE": "0"})
            profile.write_text("graphics_scale\t1,1.5\n")
            self.assertEqual(launch.profile_options(profile, Path(tmp), options), {})

    def test_frame_generation_caps_a_profile_rate_at_30_only_where_supported(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            profile = root / "game.tsv"
            (root / "pack.tsv").write_text(f"build\tmain={'9' * 32}\n")
            options = {"fps": "profile", "mode": "profile", "framegen": "on"}
            fg = {"DM_LSFG": "1", "DM_FG_BACKEND": "zerofg", "DM_LSFG_TARGET": "60"}
            profile.write_text("fps_limit\t60\n")
            env = launch.framegen_options(profile, root, options)
            self.assertEqual(env["DM_FPS_LIMIT"], "30")
            self.assertLessEqual(fg.items(), env.items())
            self.assertEqual(launch.framegen_options(profile, root, {**options, "fps": "60"})["DM_FPS_LIMIT"], "60")
            profile.write_text("fps_limit\t60\nfps_limit_min\t45\n")
            self.assertEqual(launch.framegen_options(profile, root, options), fg)
            self.assertEqual(launch.framegen_options(profile, root, {**options, "framegen": "off"}), {})
            lsfg = launch.framegen_options(profile, root, {**options, "framegen": "lsfg"})
            self.assertEqual(lsfg["DM_FG_BACKEND"], "lsfg")

    def test_fill_needs_aspect_rows_for_the_installed_build(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            profile = root / "game.tsv"
            build = "94ceae325c205c4b9d6f7235552f28fd"
            (root / "pack.tsv").write_text(f"build\tmain={build}\n")
            options = {"fps": "profile", "mode": "profile", "fit": "fill"}
            profile.write_text(f"aspect_plan\t{build}\twidth_movz\tm0xe99f44\t01f080d2\n")
            env = launch.profile_options(profile, root, options)
            self.assertEqual(env, {"DM_ASPECT_PLAN": f"{build},width_movz,m0xe99f44,01f080d2",
                                   "DM_VK_PICTURE_ASPECT": "5:3"})
            self.assertEqual(launch.profile_options(profile, root, {**options, "fit": "fit"}), {})
            profile.write_text(f"aspect_plan\t{'0' * 32}\twidth_movz\tm0xe99f44\t01f080d2\n")
            self.assertEqual(launch.profile_options(profile, root, options), {})

    def test_game_uses_its_profile_rate_and_a_larger_alsa_period(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            profile = root / "runtime/tools/games/0100000011D90000/game.tsv"
            profile.parent.mkdir(parents=True)
            row = "94ceae325c205c4b9d6f7235552f28fd\tfps_i32\t@0x4afc868\t1\t0\tUnity targetFrameRate"
            profile.write_text("fps_lock\t" + row + "\n")
            result = root / "result.json"
            result.write_text(json.dumps({
                "title": "0100000011D90000", "profile": "profile", "seed": "seed",
                "game_profile": str(profile),
                "romfs": str(root / "Some Game.nup") + ":base", "pack": str(root), "dlc": [],
            }))
            with patch.dict(launch.os.environ, {}, clear=True), \
                    patch.object(launch, "RUN", root / "run"), \
                    patch.object(launch, "stage_dlc"), \
                    patch.object(launch.fcntl, "flock", wraps=launch.fcntl.flock) as lock, \
                    patch.object(launch.os, "dup2"), \
                    patch.object(launch.os, "chdir"), \
                    patch.object(launch.os, "execve") as execute:
                launch.launch(root, root / "peanuts", result)
                launch.os.close(lock.call_args.args[0])
                env = execute.call_args.args[2]
                # The save is with BananaOS's other saves, under the game's file name; the rest in Peanuts' cache.
                self.assertEqual(env["DM_SAVE"], str(root / "saves/switch/Some Game"))
                self.assertNotIn(root / "saves", Path(env["DM_SAVE_WORK"]).parents)
                self.assertEqual(env["DM_TEMP"], str(root / "peanuts/cache/games/Some Game/temp"))
                self.assertTrue((root / "banana/logs/peanuts-native/games/Some Game").is_dir())
                self.assertNotIn("DM_FPS_TARGET", env)
                self.assertEqual(env["DM_FPS_LOCK_ROWS"], row.replace("\t", ","))
                self.assertEqual(env["SDL_AUDIO_DEVICE_SAMPLE_FRAMES"], "2048")
                self.assertEqual(env["SDL_AUDIODRIVER"], "alsa")
                self.assertEqual(env["PN_COMPANION_ROOT"], str(root / "peanuts/companions"))

    def test_frame_limit_rows_preserve_build_guards_and_reject_ambiguous_fields(self):
        with tempfile.TemporaryDirectory() as tmp:
            profile = Path(tmp) / "game.tsv"
            profile.write_text("name\tA game without an engine limiter\n")
            self.assertEqual(launch.fps_lock_rows(profile), "")
            for row in ("bad\tfps_i32\t@0x4afc868\t1\t0\tlimiter",
                        "94ceae325c205c4b9d6f7235552f28fd\tfps_i32\t@0x4afc868\t1\t0\tname;extra",
                        "94ceae325c205c4b9d6f7235552f28fd\tfps_i32"):
                with self.subTest(row=row):
                    profile.write_text("fps_lock\t" + row + "\n")
                    with self.assertRaisesRegex(ValueError, "Invalid engine frame-limit"):
                        launch.fps_lock_rows(profile)
    def test_dlc_links_point_to_original_nup_and_stale_links_are_removed(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            nup = root / "game.nup"
            nup.write_bytes(b"original")
            aoc = root / "volatile" / "aoc"
            launch.stage_dlc(aoc, [["1.nup", str(nup)]])
            self.assertEqual((aoc / "1.nup").resolve(), nup)
            launch.stage_dlc(aoc, [["2.nup", str(nup)]])
            self.assertFalse((aoc / "1.nup").exists())
            self.assertEqual(nup.read_bytes(), b"original")

    def test_unrelated_files_are_not_removed(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            note = root / "note"
            note.write_bytes(b"keep")
            launch.stage_dlc(root, [])
            self.assertEqual(note.read_bytes(), b"keep")

    def test_invalid_index_cannot_escape_the_runtime_directory(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            with self.assertRaisesRegex(ValueError, "Invalid DLC"):
                launch.stage_dlc(root, [["../outside.nup", "/missing.nup"]])
            self.assertEqual(list(root.iterdir()), [])


unittest.main()
