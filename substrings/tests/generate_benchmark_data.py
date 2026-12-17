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

from pathlib import Path
import argparse
import random

HERE = Path(__file__).resolve().parent
DATA = HERE / "data" / "benchmarks"


def write_bytes(out_dir: Path, name: str, data: bytes) -> None:
    (out_dir / name).write_bytes(data)


def make_uniform8(size: int, seed: int) -> bytes:
    rng = random.Random(seed)
    return bytes(rng.randrange(8) for _ in range(size))


def make_random(size: int, seed: int) -> bytes:
    rng = random.Random(seed)
    return bytes(rng.randrange(256) for _ in range(size))


def io_name(size: int) -> str:
    mib = size // (1024 * 1024)
    if size % (1024 * 1024) == 0:
        return f"io_{mib}mb.bin"
    return f"io_{size}.bin"


def cpu_name(kind: str, mib: int) -> str:
    return f"{kind}_{mib}mb.bin"


def write_repeated(out_dir: Path, name: str, size: int) -> None:
    """Write a deterministic byte pattern without holding the whole file in memory."""
    pattern = bytes(range(8))
    chunk = pattern * (1 << 20 // len(pattern))
    remaining = size

    with (out_dir / name).open("wb") as file:
        while remaining:
            part = chunk[:min(remaining, len(chunk))]
            file.write(part)
            remaining -= len(part)


def main() -> None:
    parser = argparse.ArgumentParser(description="Generate deterministic benchmark datasets.")
    parser.add_argument("--small", type=int, default=65536)
    parser.add_argument("--medium", type=int, default=1048576)
    parser.add_argument("--large", type=int, default=4194304)
    parser.add_argument("--seed", type=int, default=12345)
    parser.add_argument(
        "--io-sizes",
        type=int,
        nargs="*",
        default=[],
        help="Optional large I/O sizes in bytes, for example 67108864 536870912.",
    )
    parser.add_argument(
        "--cpu-mb",
        type=int,
        nargs="*",
        default=[],
        help="Optional CPU sizes in MiB, for example 12.",
    )
    parser.add_argument(
        "--data-dir",
        default=None,
        help="Optional output directory. Defaults to tests/data/benchmarks.",
    )
    args = parser.parse_args()

    out_dir = Path(args.data_dir) if args.data_dir else DATA
    out_dir.mkdir(parents=True, exist_ok=True)

    write_bytes(out_dir, "uniform8_small.bin", make_uniform8(args.small, args.seed))
    write_bytes(out_dir, "uniform8_medium.bin", make_uniform8(args.medium, args.seed + 1))
    write_bytes(out_dir, "uniform8_large.bin", make_uniform8(args.large, args.seed + 2))
    write_bytes(out_dir, "random_small.bin", make_random(args.small, args.seed + 3))
    write_bytes(out_dir, "random_medium.bin", make_random(args.medium, args.seed + 4))

    for mib in args.cpu_mb:
        if mib <= 0:
            raise ValueError("--cpu-mb values must be positive")
        size = mib * 1024 * 1024
        write_bytes(out_dir, cpu_name("uniform8", mib), make_uniform8(size, args.seed + 10 + mib))
        write_bytes(out_dir, cpu_name("random", mib), make_random(size, args.seed + 110 + mib))

    for size in args.io_sizes:
        if size <= 0:
            raise ValueError("--io-sizes values must be positive")
        write_repeated(out_dir, io_name(size), size)

    print(f"generated {len(list(out_dir.iterdir()))} benchmark files in {out_dir}")


if __name__ == "__main__":
    main()
