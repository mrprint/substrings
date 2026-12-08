#!/usr/bin/env python3
# The MIT License (MIT)
#
# Copyright (c) 2023 github.com/mrprint
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
# THE SOFTWARE.

"""Benchmark suite plan and optional runner for substrings.

The script prints the plan by default. It does not execute any benchmark
unless --run is given.
"""

from __future__ import annotations

from pathlib import Path
import argparse
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
DATA = HERE / "data" / "benchmarks"

CPU_FILES = [
    "uniform8_small.bin",
    "uniform8_medium.bin",
    "uniform8_large.bin",
    "random_small.bin",
    "random_medium.bin",
]

IO_FILES = [
    "io_64mb.bin",
    "io_512mb.bin",
]

EXTRA_FILES = [
    "uniform8_medium.bin",
    "uniform8_large.bin",
    "random_medium.bin",
]

EXTRA_SMALL_FILES = [
    "uniform8_medium.bin",
    "random_medium.bin",
]


def default_executable() -> Path:
    candidates = [
        ROOT / "build-tests-release" / "substrings" / "tests" / "Release" / "substrings_benchmarks.exe",
        ROOT / "build-tests-release" / "substrings" / "tests" / "substrings_benchmarks",
    ]
    for candidate in candidates:
        if candidate.exists():
            return candidate
    return candidates[0]


def command(exe: Path, args: list[str]) -> list[str]:
    return [str(exe), *args]


def make_generation_steps() -> list[tuple[str, list[str]]]:
    generator = HERE / "generate_benchmark_data.py"
    return [
        (
            "generate small CPU datasets",
            [sys.executable, str(generator)],
        ),
        (
            "generate large I/O datasets",
            [sys.executable, str(generator), "--io-sizes", "67108864", "536870912"],
        ),
    ]


def make_core_steps(exe: Path, repeat: int, quiet: bool) -> list[tuple[str, list[str]]]:
    steps: list[tuple[str, list[str]]] = []

    steps.append(
        (
            "log2",
            command(
                exe,
                ["--mode", "log2", "--repeat", str(repeat)] + (["--quiet"] if quiet else []),
            ),
        )
    )

    for name in CPU_FILES:
        path = DATA / name
        common = [
            "--file", str(path),
            "--min", "6",
            "--max", "10",
            "--skip", "3",
            "--top", "100",
            "--repeat", str(repeat),
        ]
        if quiet:
            common.append("--quiet")

        for mode in ("entropy", "process", "top", "matcher", "concurrent", "concurrent_top"):
            steps.append(
                (
                    f"{name}:{mode}",
                    command(exe, ["--mode", mode, *common]),
                )
            )

    return steps


def make_extra_steps(exe: Path, repeat: int, quiet: bool) -> list[tuple[str, list[str]]]:
    steps: list[tuple[str, list[str]]] = []

    for name in EXTRA_FILES:
        path = DATA / name
        common = [
            "--file", str(path),
            "--min", "6",
            "--max", "10",
            "--skip", "3",
            "--top", "100",
            "--repeat", str(repeat),
        ]
        if quiet:
            common.append("--quiet")

        steps.append(
            (
                f"{name}:reserve",
                command(exe, ["--mode", "reserve", *common]),
            )
        )
        steps.append(
            (
                f"{name}:pool",
                command(exe, ["--mode", "pool", *common]),
            )
        )

        for factor in (1.0, 1.5, 2.0, 4.0):
            steps.append(
                (
                    f"{name}:threads_{factor:g}x",
                    command(
                        exe,
                        ["--mode", "threads", *common, "--thread-factor", str(factor)],
                    ),
                )
            )

        steps.append(
            (
                f"{name}:process_file",
                command(exe, ["--mode", "process_file", *common]),
            )
        )

    for name in EXTRA_SMALL_FILES:
        path = DATA / name
        common = [
            "--file", str(path),
            "--min", "6",
            "--max", "10",
            "--skip", "3",
            "--top", "100",
            "--repeat", str(repeat),
        ]
        if quiet:
            common.append("--quiet")

        steps.append(
            (
                f"{name}:lengths",
                command(exe, ["--mode", "lengths", *common]),
            )
        )
        steps.append(
            (
                f"{name}:entropy_variants",
                command(exe, ["--mode", "entropy_variants", *common]),
            )
        )
        steps.append(
            (
                f"{name}:ascii_filter",
                command(exe, ["--mode", "ascii_filter", *common]),
            )
        )
        steps.append(
            (
                f"{name}:truncate",
                command(exe, ["--mode", "truncate", *common]),
            )
        )

    return steps


def make_io_steps(exe: Path, repeat: int, quiet: bool) -> list[tuple[str, list[str]]]:
    steps: list[tuple[str, list[str]]] = []

    for name in IO_FILES:
        path = DATA / name
        base = ["--mode", "io", "--file", str(path), "--repeat", str(repeat)]
        if quiet:
            base.append("--quiet")

        steps.append(
            (
                f"{name}:whole:warm",
                command(exe, [*base, "--io-variant", "whole", "--cache", "warm"]),
            )
        )

        steps.append(
            (
                f"{name}:io_policies",
                command(exe, ["--mode", "io_policies", "--file", str(path), "--repeat", str(repeat)]
                        + (["--quiet"] if quiet else [])),
            )
        )

        for policy in ("auto", "parallel", "sequential"):
            steps.append(
                (
                    f"{name}:concurrent:{policy}",
                    command(exe, ["--mode", "concurrent", "--file", str(path),
                                  "--io-policy", policy, "--repeat", str(repeat)]
                            + (["--quiet"] if quiet else [])),
                )
            )

        for slice_size in (1048576, 4194304):
            steps.append(
                (
                    f"{name}:sequential:{slice_size}",
                    command(
                        exe,
                        [*base, "--io-variant", "sequential", "--slice", str(slice_size), "--cache", "warm"],
                    ),
                )
            )

        for variant in ("shared_mutex", "open_per_chunk_mutex"):
            for threads in (4, 8):
                steps.append(
                    (
                        f"{name}:{variant}:threads={threads}",
                        command(
                            exe,
                            [
                                *base,
                                "--io-variant", variant,
                                "--slice", "1048576",
                                "--threads", str(threads),
                                "--cache", "warm",
                            ],
                        ),
                    )
                )

        for pattern in ("striped", "contiguous"):
            for threads in (4, 8):
                steps.append(
                    (
                        f"{name}:own_stream:{pattern}:threads={threads}",
                        command(
                            exe,
                            [
                                *base,
                                "--io-variant", "own_stream",
                                "--io-pattern", pattern,
                                "--slice", "1048576",
                                "--threads", str(threads),
                                "--cache", "warm",
                            ],
                        ),
                    )
                )

        steps.append(
            (
                f"{name}:whole:cold",
                command(
                    exe,
                    ["--mode", "io", "--file", str(path), "--repeat", "1",
                     "--io-variant", "whole", "--cache", "cold"]
                    + (["--quiet"] if quiet else []),
                ),
            )
        )

    return steps


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Print or run the substrings benchmark suite plan."
    )
    parser.add_argument(
        "--run",
        action="store_true",
        help="Execute the listed commands. Without this flag, only print the plan.",
    )
    parser.add_argument(
        "--generate",
        action="store_true",
        help="Generate the CPU and large I/O datasets before running the plan.",
    )
    parser.add_argument(
        "--phase",
        choices=("core", "extra", "io", "all"),
        default="all",
        help="Which part of the plan to print or run.",
    )
    parser.add_argument(
        "--exe",
        type=Path,
        default=None,
        help="Path to the substrings_benchmarks executable.",
    )
    parser.add_argument("--repeat", type=int, default=3, help="Repeat count for each benchmark.")
    parser.add_argument("--quiet", action="store_true", help="Suppress concurrent progress output.")
    args = parser.parse_args()

    exe = args.exe if args.exe is not None else default_executable()

    generation_steps = make_generation_steps()
    core_steps = make_core_steps(exe, args.repeat, args.quiet)
    extra_steps = make_extra_steps(exe, args.repeat, args.quiet)
    io_steps = make_io_steps(exe, args.repeat, args.quiet)

    plan: list[tuple[str, list[str]]] = []
    if args.phase in ("core", "all"):
        plan.extend(core_steps)
    if args.phase in ("extra", "all"):
        plan.extend(extra_steps)
    if args.phase in ("io", "all"):
        plan.extend(io_steps)

    if args.generate:
        plan = generation_steps + plan

    print(f"Executable: {exe}")
    print(f"Data directory: {DATA}")
    print(f"Commands: {len(plan)}")

    missing_io = [name for name in IO_FILES if not (DATA / name).exists()]
    if missing_io and args.phase in ("io", "all"):
        print(
            "Missing I/O data: "
            + ", ".join(missing_io)
            + ". Generate it with --generate or "
            + "python tests/generate_benchmark_data.py --io-sizes 67108864 536870912"
        )

    print()

    for index, (label, cmd) in enumerate(plan, start=1):
        print(f"[{index:02d}] {label}")
        print("    " + " ".join(str(part) for part in cmd))

    if not args.run:
        print()
        print("Plan printed only. Add --run to execute it.")
        return 0

    print()
    for index, (label, cmd) in enumerate(plan, start=1):
        print(f"[{index:02d}] {label}")
        print("    " + " ".join(str(part) for part in cmd))
        print()
        subprocess.run(cmd, check=True)
        print()

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
