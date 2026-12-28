# SPDX-FileCopyrightText: Copyright (c) 2025-2026 XSigma
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 OR LicenseRef-Commercial

"""Optional Bazel compiler launchers and analysis using the actual action graph."""

import hashlib
import json
import os
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any, TYPE_CHECKING

if TYPE_CHECKING:
    from .bazel import BazelBuild


def required_tool(*names: str) -> str:
    for name in names:
        tool = shutil.which(name)
        if tool:
            # Preserve clang++/gcc driver names: resolving their symlinks can
            # change C++ linking into C-driver linking.
            return str(Path(tool).absolute())
    raise RuntimeError("Required tool not found: " + " or ".join(names))


def analysis_arguments(arguments: list[str]) -> list[str]:
    """Remove compiler outputs/instrumentation; retain the selected ABI and includes."""
    result = []
    skip = False
    for argument in arguments[1:]:
        if skip:
            skip = False
            continue
        if argument in {"-o", "-MF", "-MT", "-MQ"}:
            skip = True
        elif argument not in {
            "-c",
            "-MD",
            "-MMD",
            "--coverage",
        } and not argument.startswith(
            ("-fprofile-", "-fcoverage-", "-flto", "-frandom-seed=")
        ):
            result.append(argument)
    return result


def compilation_database(
    graph: dict[str, Any], execution_root: Path, compiler: str
) -> list[dict[str, Any]]:
    """Keep only first-party library sources, as in the CMake analysis targets."""
    entries = {}
    for action in graph.get("actions", []):
        arguments = action.get("arguments", [])
        if action.get("mnemonic") != "CppCompile" or "-c" not in arguments:
            continue
        source = arguments[arguments.index("-c") + 1]
        if not source.startswith("src/") or Path(source).suffix not in {
            ".cpp",
            ".cc",
            ".cxx",
        }:
            continue
        path = str(execution_root / source)
        entries[path] = {
            "directory": str(execution_root),
            "file": path,
            "arguments": [compiler, *analysis_arguments(arguments)],
        }
    if not entries:
        raise RuntimeError(
            "Bazel action graph contains no first-party C++ compilation actions"
        )
    return [entries[name] for name in sorted(entries)]


def system_include_arguments(output: str) -> list[str]:
    """Clang's verbose preprocessor search list, including framework roots."""
    result = []
    active = False
    for line in output.splitlines():
        value = line.strip()
        if value == "#include <...> search starts here:":
            active = True
        elif value == "End of search list.":
            break
        elif active:
            framework = value.endswith(" (framework directory)")
            result += [
                "-iframework" if framework else "-isystem",
                value.removesuffix(" (framework directory)"),
            ]
    if not result:
        raise RuntimeError(
            "Unable to determine the selected compiler's system include paths"
        )
    return result


class BazelFeatures:
    """Configure compiler wrappers and analyze the first-party Bazel action graph."""

    def __init__(self, build: "BazelBuild") -> None:
        self.build = build
        self.features = build.settings["features"]
        self.directory = (
            build.options.analysis_dir or build.root / "build-bazel-analysis"
        ).resolve()
        self.tools: dict[str, str] = {}

    def configure(self) -> None:
        """Resolve requested tools and configure Bazel compiler and analysis flags."""
        from .bazel import compiler_pair

        for feature, names in {
            "clangtidy": ("clang-tidy",),
            "iwyu": ("include-what-you-use", "iwyu"),
            "cppcheck": ("cppcheck",),
            "icecc": ("icecc",),
            "sccache": ("sccache",),
        }.items():
            if feature in self.features:
                self.tools[feature] = required_tool(*names)
        pair = compiler_pair(self.build.settings["compiler"])
        if pair is None:
            raise ValueError("Bazel analysis requires an explicit compiler")
        self.compiler = required_tool(pair[1])
        if (
            self.features & {"clangtidy", "iwyu"}
            and "clang" not in Path(self.compiler).name
        ):
            raise ValueError("clangtidy/iwyu require a Clang toolchain")
        self.directory.mkdir(parents=True, exist_ok=True)
        if "lto" in self.features:
            if "coverage" in self.build.actions or self.build.options.sanitizer:
                print(
                    "LTO skipped: coverage/sanitizer instrumentation takes precedence",
                    flush=True,
                )
            else:
                flag = "-flto=thin" if "clang" in Path(self.compiler).name else "-flto"
                self.build.flags += ["--copt=" + flag, "--linkopt=" + flag]
        launcher = self.tools.get("icecc") or self.tools.get("sccache")
        if launcher:
            if "icecc" in self.tools and os.environ.get("ICECC"):
                setting = os.environ["ICECC"]
                self.build.flags.append("--action_env=ICECC=" + setting)
                if setting in {"no", "disable"}:
                    print(
                        "ICECC distributed compilation disabled by ICECC=" + setting,
                        flush=True,
                    )
            if "icecc" in self.tools and "sccache" in self.tools:
                print(
                    "ICECC takes precedence over SCCACHE; "
                    "verify SCCACHE separately without ICECC",
                    flush=True,
                )
            # Use the real compiler during toolchain detection/linking. Launchers
            # apply only to first-party source compilation, not dependencies.
            wrappers = []
            for driver in pair:
                compiler = required_tool(driver)
                identity = hashlib.sha256((compiler + launcher).encode()).hexdigest()[
                    :16
                ]
                wrapper = self.directory / "launchers" / identity / Path(compiler).name
                wrapper.parent.mkdir(parents=True, exist_ok=True)
                content = (
                    "#!" + sys.executable + "\n"
                    "import os, sys\n"
                    "args = sys.argv[1:]\n"
                    "source = args[args.index('-c') + 1] if '-c' in args else ''\n"
                    "compile_source = source.startswith('src/') or "
                    "source.startswith('Testing/') or source.startswith('Examples/')\n"
                    "command = "
                    + repr([launcher, compiler])
                    + " if compile_source else "
                    + repr([compiler])
                    + "\n"
                    "os.execv(command[0], command + args)\n"
                )
                if not wrapper.exists() or wrapper.read_text() != content:
                    wrapper.write_text(content)
                    wrapper.chmod(0o755)
                wrappers.append(str(wrapper))
            self.build.flags += [
                "--repo_env=CC=" + wrappers[0],
                "--repo_env=CXX=" + wrappers[1],
            ]
            # The cache service/ICECC daemon lives outside the compiler sandbox.
            self.build.flags.append("--strategy=CppCompile=local")
            print("Compiler launcher:", launcher, flush=True)

    def analyze(self) -> None:
        """
        Run requested analysis tools on the compilation database and collect reports.
        """
        if not self.features & {"clangtidy", "iwyu", "cppcheck"}:
            return
        build = self.build
        execution_root = Path(build.info("execution_root"))
        query = 'mnemonic("CppCompile", deps(set(' + " ".join(build.targets) + ")))"
        graph = json.loads(
            build.run(
                "aquery", ["--output=jsonproto", query], targets=False, capture=True
            ).stdout
        )
        entries = compilation_database(graph, execution_root, self.compiler)
        database = self.directory / "compile_commands.json"
        database.write_text(json.dumps(entries, indent=2) + "\n")
        print("Analysis compilation database:", database, flush=True)
        failures = []
        iwyu_includes = []
        if "iwyu" in self.tools:
            entry = entries[0]
            source = str(Path(entry["file"]).relative_to(execution_root))
            arguments = [arg for arg in entry["arguments"][1:] if arg != source]
            probe = subprocess.run(
                [self.compiler, *arguments, "-E", "-x", "c++", "-v", "-"],
                input="",
                cwd=execution_root,
                text=True,
                capture_output=True,
                check=True,
            )
            (self.directory / "compiler-includes.log").write_text(probe.stderr)
            iwyu_includes = system_include_arguments(probe.stderr)

        def analyze_entry(task: tuple[str, dict[str, Any]]) -> tuple[int, Path]:
            feature, entry = task
            arguments = entry["arguments"][1:]
            if feature == "clangtidy":
                # The input is passed separately to clang-tidy.
                source = str(Path(entry["file"]).relative_to(execution_root))
                arguments = [arg for arg in arguments if arg != source]
                command = [self.tools[feature], entry["file"], "--quiet"]
                config = build.root / ".clang-tidy"
                if config.is_file():
                    command.append("--config-file=" + str(config))
                command += ["--", *arguments]
            else:
                # Bazel's dependency headers take precedence over SDK fallbacks.
                command = [self.tools[feature], *arguments, *iwyu_includes]
            result = subprocess.run(
                command, cwd=execution_root, text=True, capture_output=True
            )
            log = self.directory / (Path(entry["file"]).name + "." + feature + ".log")
            log.write_text(result.stdout + result.stderr)
            print(
                feature
                + ": "
                + Path(entry["file"]).name
                + " (exit "
                + str(result.returncode)
                + ")",
                flush=True,
            )
            return result.returncode, log

        tasks = [
            (feature, entry)
            for feature in ("clangtidy", "iwyu")
            if feature in self.tools
            for entry in entries
        ]
        with ThreadPoolExecutor(max_workers=build.options.jobs) as executor:
            for status, log in executor.map(analyze_entry, tasks):
                if status:
                    failures.append(log)
        if "cppcheck" in self.tools:
            command = [
                self.tools["cppcheck"],
                "--project=" + str(database),
                "--enable=warning,style,performance,portability",
                "--inline-suppr",
                "--xml",
                "--xml-version=2",
                "--suppress=missingIncludeSystem",
                "--suppress=missingInclude",
                "--suppress=checkersReport",
            ]
            result = subprocess.run(
                command, cwd=execution_root, text=True, capture_output=True
            )
            log = self.directory / "cppcheck.xml"
            log.write_text(result.stderr)
            errors = ET.fromstring(result.stderr).findall(".//error[@severity='error']")
            print("cppcheck:", len(errors), "errors; report:", log, flush=True)
            if result.returncode or errors:
                failures.append(log)
        if failures:
            for log in failures:
                print("Analysis failed:", log, flush=True)
                print(log.read_text()[-6000:], flush=True)
            raise RuntimeError(
                "Bazel static analysis failed; see reports in " + str(self.directory)
            )
        print("Bazel static analysis completed; reports:", self.directory, flush=True)
