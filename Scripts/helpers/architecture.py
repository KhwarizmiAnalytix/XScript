# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Target selection shared by the CMake and Bazel setup commands."""

import argparse
import os
import re
import sys
from pathlib import Path
from typing import Optional


def add_bits(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--bits",
        type=int,
        choices=(32, 64),
        help="Windows target width (32 for x86, 64 for x64). Defaults to toolchain.",
    )


def bazel_flags(bits: Optional[int]) -> list[str]:
    if bits is None:
        return []
    if sys.platform != "win32":
        raise ValueError("--bits requires a Windows build host")
    # Windows defaults to a manifest, but the tests open their data by relative path.
    flags = ["--enable_runfiles"]
    if bits == 32:
        return flags + [
            "--platforms=//bazel:windows_x86",
            "--cpu=x64_x86_windows",
            "--extra_toolchains=@local_config_cc//:cc-toolchain-x64_x86_windows",
        ]
    return flags + ["--platforms=//bazel:windows_x64"]


def build_directory(root: Path, bits: Optional[int], default: str) -> Path:
    if bits is None:
        return root / default
    return root / ("build-x86" if bits == 32 else "build-x64")


def cmake_flags(bits: Optional[int], generator: str, compiler: str) -> list[str]:
    if bits is None:
        return []
    if sys.platform != "win32":
        raise ValueError("--bits requires a Windows build host")
    if generator.startswith("Visual Studio"):
        return ["-A", "Win32" if bits == 32 else "x64"]
    if not generator.startswith("Ninja") or compiler not in (
        "clang-cl",
        "clang",
        "msvc",
    ):
        raise ValueError("--bits requires Visual Studio or Ninja with Clang or MSVC")
    if compiler == "msvc":
        return []  # cl.exe targets the architecture of the developer prompt.
    cpu = "i686" if bits == 32 else "x86_64"
    return [
        f"-DCMAKE_{lang}_COMPILER_TARGET={cpu}-pc-windows-msvc" for lang in ("C", "CXX")
    ]


def check_target(
    build: Path, bits: Optional[int], generator: str, compiler: str
) -> None:
    """Do not silently reuse a build configured for the other target."""
    if bits is None:
        return
    for path in build.glob("CMakeFiles/*/CMakeCXXCompiler.cmake"):
        match = re.search(
            r'set\(CMAKE_CXX_SIZEOF_DATA_PTR "(\d+)"', path.read_text(encoding="utf-8")
        )
        if match and int(match[1]) * 8 != bits:
            raise ValueError(
                f"{build} targets a different width. Choose another --build-dir."
            )
    if generator.startswith("Ninja"):
        arch = "x86" if bits == 32 else "x64"
        current = os.environ.get("VSCMD_ARG_TGT_ARCH")
        if (current or compiler == "msvc") and current != arch:
            raise ValueError(f"Run Ninja from a Visual Studio {arch} developer prompt.")
