# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Configure, build, test, and install XScript using Logging's dotted-action CLI."""

import argparse
import os
import subprocess
import sys
from pathlib import Path
from typing import Iterator, Optional

from .architecture import add_bits, build_directory, check_target, cmake_flags
from .xscript_cli import (
    boolean,
    BOOLEAN_OPTIONS,
    build_type,
    check_cache,
    lint_command,
    normalize,
    preserve_build,
    ROOT,
    run_commands,
)


def parser() -> argparse.ArgumentParser:
    result = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    result.add_argument(
        "action",
        nargs="?",
        default="config.build.test",
        help=(
            "Dot-separated actions and feature tokens, "
            "config.build.test.release.ninja.clang, cleanbuild, clean, install, "
            "lint, lint-init"
        ),
    )
    result.add_argument("--source-dir", type=Path, default=ROOT)
    add_bits(result)
    result.add_argument("--build-dir", type=Path)
    result.add_argument(
        "--build-type",
        type=build_type,
        choices=["Debug", "Release", "RelWithDebInfo", "MinSizeRel"],
        default=None,
    )
    result.add_argument(
        "--generator", type=lambda name: "Ninja" if name.lower() == "ninja" else name
    )
    result.add_argument(
        "--compiler", choices=["default", "clang", "clang-cl", "gcc", "msvc"]
    )
    result.add_argument("--cxx-standard", choices=[20, 23], type=int)
    for name in BOOLEAN_OPTIONS:
        result.add_argument("--" + name, type=boolean)
    result.add_argument(
        "--cache-backend",
        choices=["none", "auto", "ccache", "sccache", "buildcache"],
        help="Compiler cache backend: none, auto, ccache, sccache, buildcache",
    )
    result.add_argument("--lto-mode", choices=["off", "thin", "full", "ipo", "auto"])
    result.add_argument("--sanitizer-types")
    result.add_argument("--install-prefix", type=Path)
    result.add_argument("--prefix-path")
    result.add_argument(
        "--jobs", "--parallel", type=int, default=min(os.cpu_count() or 2, 8)
    )
    result.add_argument("--test-filter", help="CTest test-name regular expression")
    result.add_argument("--test-label", help="CTest label regular expression")
    result.add_argument("--target", help="Optional build target")
    result.add_argument(
        "-D", dest="definitions", action="append", default=[], metavar="NAME=VALUE"
    )
    result.add_argument("--dry-run", action="store_true")
    return result


def commands(args: argparse.Namespace) -> Iterator[list[str]]:
    """Yield CMake and test commands in the requested execution order."""
    options, actions, features = normalize(args)
    if not args.build_dir:
        parts = ["build", options.generator.lower().replace(" ", "_")]
        if options.shared == "OFF":
            parts.append("static")
        for feature in ("clangtidy", "iwyu", "coverage", "sanitizer", "instruments"):
            if getattr(options, feature) == "ON":
                parts.append(feature)
        if options.compiler not in {"clang", "default"}:
            parts.append(options.compiler)
        if options.build_type != "Release":
            parts.append(options.build_type.lower())
        args.build_dir = build_directory(ROOT, args.bits, "_".join(parts))
    options.build_dir = args.build_dir
    args = options
    if args.bits:
        if args.generator == "default":
            args.generator = "Ninja"
        if args.compiler == "default":
            args.compiler = "clang-cl"
    build = str(args.build_dir.resolve())

    if not actions and features == {"coverage"}:
        yield [sys.executable, str(ROOT / "Scripts/coverage.py"), "--build-dir", build]

    for action in actions:
        if action in {"lint", "lint-init"}:
            yield lint_command(action == "lint-init")
        elif action == "config":
            command = [
                "cmake",
                "-S",
                str(args.source_dir.resolve()),
                "-B",
                build,
                "-DCMAKE_BUILD_TYPE=" + args.build_type,
                "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON",
                "-DCMAKE_RUNTIME_OUTPUT_DIRECTORY="
                + str(args.build_dir.resolve() / "bin"),
                "-DCMAKE_LIBRARY_OUTPUT_DIRECTORY="
                + str(args.build_dir.resolve() / "lib"),
                "-DCMAKE_ARCHIVE_OUTPUT_DIRECTORY="
                + str(args.build_dir.resolve() / "lib"),
                "-DXSCRIPT_CXX_STANDARD=" + str(args.cxx_standard),
                "-DBUILD_SHARED_LIBS=" + args.shared,
                "-DBUILD_TESTING=" + args.testing,
                "-DXSCRIPT_WITH_INSTRUMENTS=" + args.instruments,
                "-DXSCRIPT_SANITIZER_TYPE=" + args.sanitizer_types,
            ]
            for name in BOOLEAN_OPTIONS:
                if name in {"shared", "testing", "instruments"}:
                    continue
                command.append(
                    "-DXSCRIPT_ENABLE_" + name.upper() + "=" + getattr(args, name)
                )
            cache_backend = args.cache_backend
            command.append("-DXSCRIPT_CACHE_BACKEND=" + cache_backend)
            command.append(
                "-DXSCRIPT_LTO_MODE="
                + (args.lto_mode or ("auto" if args.lto == "ON" else "off"))
            )
            if args.generator != "default":
                command += ["-G", args.generator]
            command += cmake_flags(args.bits, args.generator, args.compiler)
            if args.compiler == "clang-cl":
                if args.generator.startswith("Visual Studio"):
                    command += ["-T", "ClangCL"]
                else:
                    command += [
                        "-DCMAKE_C_COMPILER=clang-cl",
                        "-DCMAKE_CXX_COMPILER=clang-cl",
                    ]
            if args.compiler in {"clang", "gcc"}:
                command.append(
                    "-DCMAKE_CXX_COMPILER="
                    + ("clang++" if args.compiler == "clang" else "g++")
                )
            if args.compiler == "msvc":
                command.append("-DCMAKE_CXX_COMPILER=cl")
            if args.install_prefix:
                command.append(
                    "-DCMAKE_INSTALL_PREFIX=" + str(args.install_prefix.resolve())
                )
            if args.prefix_path:
                command.append("-DCMAKE_PREFIX_PATH=" + args.prefix_path)
            command += ["-D" + value for value in args.definitions]
            yield command

        elif action in {"build", "clean"}:
            command = [
                "cmake",
                "--build",
                build,
                "--config",
                args.build_type,
                "--parallel",
                str(args.jobs),
            ]
            if action == "clean" or args.target:
                command += ["--target", "clean" if action == "clean" else args.target]
            yield command
            if action == "build" and "cppcheck" in features:
                yield _cppcheck_command(args.source_dir, args.build_dir)

        elif action == "test":
            command = [
                "ctest",
                "--test-dir",
                build,
                "-C",
                args.build_type,
                "--output-on-failure",
                "--no-tests=error",
            ]
            if args.test_filter:
                command += ["-R", args.test_filter]
            if args.test_label:
                command += ["-L", args.test_label]
            yield command
            if args.coverage == "ON":
                yield [
                    sys.executable,
                    str(ROOT / "Scripts/coverage.py"),
                    "--build-dir",
                    build,
                ]

        elif action == "install":
            command = ["cmake", "--install", build, "--config", args.build_type]
            if args.install_prefix:
                command += ["--prefix", str(args.install_prefix.resolve())]
            yield command


def _cppcheck_command(source_dir: Path, build_dir: Path) -> list[str]:
    return [
        "cppcheck",
        "--enable=warning,performance,portability",
        "--error-exitcode=1",
        "--check-level=exhaustive",
        "--suppress=missingIncludeSystem",
        "--project=" + str(build_dir.resolve() / "compile_commands.json"),
        "-i" + str(source_dir.resolve() / "Testing"),
        "-i" + str(build_dir.resolve() / "_deps"),
    ]


def main(argv: Optional[list[str]] = None) -> int:
    cli = parser()
    args = cli.parse_args(argv)
    try:
        planned = list(commands(args))
        args, actions, _ = normalize(args)
        if "cleanbuild" in actions:
            if args.dry_run:
                print("Would preserve previous CMake build:", args.build_dir)
            else:
                preserve_build(args.build_dir, args.source_dir)
        if not args.dry_run and set(actions) & {
            "config",
            "clean",
            "build",
            "test",
            "install",
        }:
            check_cache(args.source_dir, args.build_dir)
            check_target(args.build_dir, args.bits, args.generator, args.compiler)
        environment = dict(os.environ)
        if args.build_dir and (
            "config" in actions or (args.build_dir / "compile_commands.json").exists()
        ):
            environment.setdefault(
                "COMPILE_COMMANDS_DIR", str(args.build_dir.resolve())
            )
        run_commands(planned, args.dry_run, environment)
    except subprocess.CalledProcessError as error:
        return error.returncode
    except (ValueError, OSError) as error:
        return cli.error(str(error))
    return 0
