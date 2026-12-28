# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Regression tests for setup argument handling and subprocess boundaries."""

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path
from types import ModuleType
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]


def load(name: str) -> ModuleType:
    spec = importlib.util.spec_from_file_location(
        name, ROOT / "Scripts" / (name + ".py")
    )
    if spec is None or spec.loader is None:
        raise ImportError(name)
    module = importlib.util.module_from_spec(spec)
    with mock.patch.object(sys, "path", [str(ROOT / "Scripts"), *sys.path]):
        spec.loader.exec_module(module)
    return module


class SetupTests(unittest.TestCase):
    """Exercise build arguments, cache validation and subprocess failures."""

    @mock.patch.object(sys, "platform", "win32")
    def test_windows_target_width(self) -> None:
        cmake = load("setup")
        load("setup_bazel")
        from helpers.bazel import BazelBuild

        for bits, arch, cpu, vs in [
            ("32", "x86", "i686", "Win32"),
            ("64", "x64", "x86_64", "x64"),
        ]:
            with self.subTest(bits=bits):
                options = ["--bits", bits]
                args = cmake.parser().parse_args(["config.build", *options])
                config, build = cmake.commands(args)
                self.assertIn(str(ROOT / ("build-" + arch)), build)
                for lang in ("C", "CXX"):
                    self.assertIn(
                        f"-DCMAKE_{lang}_COMPILER_TARGET={cpu}-pc-windows-msvc", config
                    )
                args = cmake.parser().parse_args(
                    ["config", *options, "--generator", "Visual Studio 18 2026"]
                )
                config = next(cmake.commands(args))
                self.assertEqual(config[config.index("-A") + 1], vs)
                self.assertFalse(any("_COMPILER_TARGET=" in arg for arg in config))

                with mock.patch("shutil.which", return_value="bazel"):
                    command = BazelBuild(["build.test", *options]).flags
                    self.assertIn("--platforms=//bazel:windows_" + arch, command)
                    self.assertEqual(
                        any(s.startswith("--extra_toolchains=") for s in command),
                        bits == "32",
                    )

    def test_reject_wrong_width_cache(self) -> None:
        load("setup")
        from helpers.architecture import check_target

        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp)
            info = build / "CMakeFiles/4.2/CMakeCXXCompiler.cmake"
            info.parent.mkdir(parents=True)
            info.write_text('set(CMAKE_CXX_SIZEOF_DATA_PTR "4")', encoding="utf-8")
            check_target(build, 32, "Visual Studio 18 2026", "msvc")
            with self.assertRaisesRegex(ValueError, "build-dir"):
                check_target(build, 64, "Visual Studio 18 2026", "msvc")

    def test_bazel_validation(self) -> None:
        load("setup_bazel")
        from helpers.bazel import dispatch

        for invalid in [["install"], ["build.cxx17"], ["test", "--jobs=0"]]:
            with mock.patch("sys.stderr"), self.assertRaises(SystemExit):
                dispatch(invalid)

    def test_cmake_preserves_paths_with_spaces_and_literal_definitions(self) -> None:
        module = load("setup")
        args = module.parser().parse_args(
            [
                "config.build.test",
                "--build-dir=build with spaces",
                "-DVALUE=literal;$HOME",
            ]
        )
        commands = list(module.commands(args))
        self.assertIn(str(Path("build with spaces").resolve()), commands[0])
        self.assertIn("-DVALUE=literal;$HOME", commands[0])
        self.assertEqual(commands[1][0:2], ["cmake", "--build"])
        self.assertEqual(commands[2][0], "ctest")

    def test_default_cmake_configuration(self) -> None:
        module = load("setup")
        plan = list(module.commands(module.parser().parse_args(["config.build.test"])))
        for flag in [
            "-DCMAKE_BUILD_TYPE=Release",
            "Ninja",
            "-DCMAKE_CXX_COMPILER=clang++",
            "-DBUILD_SHARED_LIBS=ON",
            str(ROOT / "build_ninja"),
        ]:
            self.assertIn(flag, plan[0])
        self.assertIn(str(ROOT / "build_ninja"), plan[1])
        self.assertIn(str(ROOT / "build_ninja"), plan[2])

    def test_feature_tokens_set_flags_and_scope_cppcheck(self) -> None:
        module = load("setup")
        args = module.parser().parse_args(
            ["config.build.test.clangtidy.iwyu.cppcheck.coverage.ICECC.SCCACHE.lto"]
        )
        commands = list(module.commands(args))
        for feature in ("CLANGTIDY", "IWYU", "COVERAGE", "ICECC", "LTO"):
            self.assertIn("-DXSCRIPT_ENABLE_" + feature + "=ON", commands[0])
        self.assertIn("-DXSCRIPT_CACHE_BACKEND=sccache", commands[0])
        self.assertEqual(commands[2][0], "cppcheck")
        self.assertIn(
            "--project=" + str(args.build_dir.resolve() / "compile_commands.json"),
            commands[2],
        )
        self.assertEqual(commands[3][0], "ctest")
        self.assertEqual(commands[4][1], str(ROOT / "Scripts/coverage.py"))

    def test_action_order_and_standalone_coverage_are_preserved(self) -> None:
        module = load("setup")
        commands = list(
            module.commands(module.parser().parse_args(["clean.config.build"]))
        )
        self.assertEqual(commands[0][-2:], ["--target", "clean"])
        self.assertIn("-S", commands[1])
        coverage = list(module.commands(module.parser().parse_args(["coverage"])))
        self.assertEqual(coverage[0][1], str(ROOT / "Scripts/coverage.py"))

    def test_invalid_action_is_rejected_before_any_command(self) -> None:
        module = load("setup")
        with self.assertRaises(ValueError):
            list(module.commands(module.parser().parse_args(["build.unknown"])))

    def test_bazel_startup_flags_and_targets(self) -> None:
        load("setup_bazel")
        from helpers.bazel import BazelBuild

        with (
            mock.patch("shutil.which", return_value="bazel"),
            mock.patch("subprocess.run") as run,
        ):
            build = BazelBuild(
                [
                    "build.test.release.clang.shared.cxx23",
                    "--batch",
                    "--output-root=output with spaces",
                    "--target=//:XScript",
                    "--target=//:contracts",
                    "--test-output=all",
                ]
            )
            build.execute()
        compile_command, test_command = [call.args[0] for call in run.call_args_list]
        self.assertEqual(compile_command[1], "--batch")
        self.assertTrue(compile_command[2].startswith("--output_user_root="))
        self.assertEqual(compile_command[3], "build")
        for flag in [
            "--define=build_shared_libs=true",
            "--cxxopt=-std=c++23",
            "--lockfile_mode=error",
            "--compilation_mode=opt",
            "--repo_env=CXX=clang++",
        ]:
            self.assertIn(flag, compile_command)
        self.assertEqual(test_command[-2:], ["//:XScript", "//:contracts"])
        self.assertIn("--test_output=all", test_command)

    def test_named_options_override_logging_style_shortcuts(self) -> None:
        module = load("setup")
        args = module.parser().parse_args(
            [
                "config.release.ninja.gcc.static.cxx20.sccache",
                "--compiler=clang",
                "--build-type=Debug",
                "--shared=ON",
                "--cache-backend=none",
                "--cxx-standard=23",
            ]
        )
        command = list(module.commands(args))[0]
        for definition in [
            "-DCMAKE_BUILD_TYPE=Debug",
            "-DCMAKE_CXX_COMPILER=clang++",
            "-DBUILD_SHARED_LIBS=ON",
            "-DXSCRIPT_CACHE_BACKEND=none",
            "-DXSCRIPT_CXX_STANDARD=23",
        ]:
            self.assertIn(definition, command)
        self.assertEqual(command[command.index("-G") + 1], "Ninja")

    def test_relocated_cache_is_rejected_without_touching_files(self) -> None:
        load("setup")
        from helpers.xscript_cli import check_cache, preserve_build

        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "source"
            build = source / "build"
            build.mkdir(parents=True)
            cache = build / "CMakeCache.txt"
            original = "CMAKE_HOME_DIRECTORY:INTERNAL=/old/source\n"
            cache.write_text(original)
            with self.assertRaisesRegex(ValueError, "another checkout"):
                check_cache(source, build)
            self.assertEqual(cache.read_text(), original)
            preserve_build(build, source)
            backups = list((source / ".build-backups").glob("build-*"))
            self.assertEqual(len(backups), 1)
            self.assertEqual((backups[0] / "CMakeCache.txt").read_text(), original)
            with self.assertRaises(ValueError):
                preserve_build(source, source)

    def test_dry_run_never_moves_a_relocated_build(self) -> None:
        module = load("setup")
        with mock.patch("helpers.cmake.preserve_build") as preserve:
            module.main(["cleanbuild.config", "--dry-run"])
        preserve.assert_not_called()

    def test_lint_is_available_from_both_build_helpers(self) -> None:
        setup = load("setup")
        bazel = load("setup_bazel")
        for token, flag in [("lint", "--all-files"), ("lint-init", "--init")]:
            command = next(setup.commands(setup.parser().parse_args([token])))
            self.assertEqual(
                command, [sys.executable, str(ROOT / "Scripts/lint.py"), flag]
            )
            with mock.patch("subprocess.run") as run:
                self.assertEqual(bazel.dispatch([token]), 0)
                self.assertEqual(run.call_args.args[0], command)

    def test_bazel_dry_run_and_failure(self) -> None:
        bazel = load("setup_bazel")
        import subprocess

        with (
            mock.patch("shutil.which", return_value="bazel"),
            mock.patch(
                "subprocess.run", side_effect=subprocess.CalledProcessError(9, "bazel")
            ) as run,
        ):
            self.assertEqual(bazel.dispatch(["build.test", "--dry-run"]), 0)
            run.assert_not_called()
            self.assertEqual(bazel.dispatch(["build.test"]), 9)
            run.assert_called_once()

    def test_every_boolean_cmake_option_has_a_definition(self) -> None:
        module = load("setup")
        from helpers.xscript_cli import BOOLEAN_OPTIONS

        options = ["--" + name + "=OFF" for name in BOOLEAN_OPTIONS]
        command = list(
            module.commands(module.parser().parse_args(["config", *options]))
        )[0]
        for name in BOOLEAN_OPTIONS:
            key = {
                "shared": "BUILD_SHARED_LIBS",
                "testing": "BUILD_TESTING",
                "instruments": "XSCRIPT_WITH_INSTRUMENTS",
            }.get(name, "XSCRIPT_ENABLE_" + name.upper())
            self.assertIn("-D" + key + "=OFF", command)


if __name__ == "__main__":
    unittest.main()
