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
import random

HERE = Path(__file__).resolve().parent
DATA = HERE / "data"


def reference_counts(data: bytes, minl: int, maxl: int, skip: int, ascii_only: bool = False):
    counts = {}
    if len(data) < minl:
        return counts

    for start in range(0, len(data) - minl + 1):
        max_len = min(maxl, len(data) - start)
        for length in range(minl, max_len + 1):
            if length % skip:
                continue
            sub = data[start:start + length]
            if ascii_only and any(byte > 127 for byte in sub):
                break
            counts[sub] = counts.get(sub, 0) + 1

    return counts


def write_bytes(name: str, data: bytes) -> None:
    (DATA / name).write_bytes(data)


def write_expected(name: str, counts) -> None:
    lines = [f"{key.decode('ascii')}\t{value}" for key, value in sorted(counts.items())]
    (DATA / name).write_text("\n".join(lines) + "\n", encoding="utf-8")


def main() -> None:
    DATA.mkdir(parents=True, exist_ok=True)

    write_bytes("edge_empty.bin", b"")
    write_bytes("edge_one.bin", b"a")
    write_bytes("edge_short.bin", b"abc")

    small = b"abcabcabc"
    write_bytes("small_ascii.txt", small)
    write_expected("expected_small_ascii.tsv", reference_counts(small, 2, 4, 2))

    mixed = bytes([0x61, 0x62, 0x80, 0x63, 0x64, 0x80, 0x65])
    write_bytes("mixed_ascii.bin", mixed)

    rng = random.Random(12345)
    write_bytes("random_4096.bin", bytes(rng.randrange(256) for _ in range(4096)))

    print(f"generated {len(list(DATA.iterdir()))} files in {DATA}")


if __name__ == "__main__":
    main()
