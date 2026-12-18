# substrings

`substrings` finds the byte sequences that occur most often in a very large
binary file - gigabytes in size - without loading the whole file into memory at
once.

It was originally written for crash-dump analysis, where the useful strings are
often repeated in slightly different forms. That is why the default fast mode
reports approximate counts and collapses near-duplicate results. When exact
counts are required, `--exact` switches off the approximations.

## What it searches for

For every byte position in the file, the tool considers windows of lengths from
`--min` to `--max`. Only lengths that are multiples of `--skip` are probed, and
a window is counted only if it passes the optional entropy and ASCII filters.
Counts are per window start position, so overlapping occurrences are counted
separately.

For example, with the defaults `--min 15 --max 30 --skip 3`, the probed lengths
are 15, 18, 21, 24, 27 and 30. Note that `--skip` filters by divisibility, not
by "every Nth length starting at min": with `--min 8 --skip 3`, the first probed
length is 9, not 8. Use `--skip 1` to probe every length, or make `--min`
divisible by `--skip`.

Two filters run before a window is counted:

- **Entropy filter** (on by default). The Shannon entropy of the window's byte
  distribution, in bits per byte, must be strictly between 2.5 and 3.5. In fast
  mode the first window that fails the filter stops the scan at that start
  position, so all longer windows from the same start are skipped. Use
  `--nofilter` to disable this filter.
- **ASCII filter** (`--ascii`). A window is kept only when every byte is 0-127.

## How results are produced

In Release builds the file is split into overlapping chunks. Each chunk is
scanned independently, and its counts are merged into one global map. Adjacent
chunks overlap in the data, but each window start position belongs to exactly
one chunk, so windows are not counted twice.

Release builds use this chunked, multithreaded path. A Debug build reads
the whole file into memory and scans it in one thread, so `--drop`,
`--scale` and `--io-policy` have no effect there.

In fast mode two approximations bound memory and time:

1. A key is accumulated from a chunk only if it occurs more than `--drop` times
   in that chunk. With the default `--drop 1`, keys seen only once in a chunk
   are discarded. A key seen once in every chunk can therefore disappear from
   the result entirely.
2. After every eighth merged chunk, a global map that has grown too large is
   truncated to its most frequent half (with a deterministic key tie-breaker).
   This keeps memory bounded but can drop globally frequent keys.

Consequently, fast-mode counts are lower bounds, and the reported ranking is an
approximation. The chunk size, and therefore the result, depends on `--scale`:
more chunks mean smaller per-chunk counts and more keys lost to the per-chunk
`--drop` filter. `--exact` removes all of these approximations.

Finally, the candidates are ordered by count (highest first) and near-duplicate
sequences are suppressed. Similarity is measured with the difflib
`SequenceMatcher` ratio at 0.8, so near-duplicate variants (for example shifted
or extended windows) are listed once. In fast mode a rejected candidate also
suppresses later candidates; in exact mode only accepted candidates do. The
output can therefore contain fewer than `--top` lines.

## Output

Results are written to standard output, one line per sequence:

```text
count <space><tab>escaped sequence
```

Example:

```text
3 	hello
2 	test test
```

The sequence is escaped like Python bytes without the `b'...'` wrapper:
printable ASCII bytes, including quotes and spaces, are printed as-is;
`\n`, `\r`, `\t` and `\\` use short escapes; all other bytes use lowercase
`\xNN`. Spaces can be hard to see in the output. Sorting is by descending
count; equal counts are ordered by descending byte order of the sequence.

The progress indicator and the run reports go to standard error, so redirecting
standard output gives clean result data. Reports are printed only in Release
builds. `--quiet` suppresses the reports and the progress indicator, and
`--no-progress` suppresses only the indicator.

Before the scan the tool prints the effective run plan: the file and its size,
the mode, the probed window lengths, the filters, the per-chunk drop setting,
the worker and chunk layout, the resolved I/O policy and device type, and the
memory budgets. This makes visible what the options actually resolve to; for
example, `--scale 0` is replaced by a heuristic value, and `--io-policy auto`
becomes `parallel` or `sequential`.

After the scan the tool prints a summary: total and calculation time, scan
throughput, start positions, evaluated windows and windows that passed the
filters, filter rejections, key-map sizes, drop and truncation losses, the
candidate pool and the number of printed and suppressed results, and peak
memory. The summary warns when fast
mode discarded keys or truncated the merged map, because the counts are then
lower bounds. `--stats` adds the chunk count and the reader/worker busy time
summed over threads.

## Requirements

- A C++23 compiler with generator support. GCC 14+ and a recent MSVC are known
  to work; the MSVC build uses `<experimental/generator>`.
- CMake 3.16 or newer.
- The submodules `cxxopts`, `parallel-hashmap`, `difflib` and the project's
  `taskflow` fork.

The MSVC build supports only x64; CMake rejects other architectures. Windows and
Linux are both supported, and the tool is reported to build with MSVC,
MinGW-w64 and GCC/Clang on Linux.

## Building

Initialize the submodules first:

```powershell
git submodule update --init --recursive
```

Windows:

```powershell
cmake -S . -B build
cmake --build build --config Release
```

Linux:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

With a multi-config generator (Visual Studio), use `--config Release`. With
Ninja or Make, the `--config` option is not needed.

The resulting executable is normally `build/substrings/Release/substrings.exe`
for a multi-config generator and `build/substrings/substrings` for a
single-config generator. A Visual Studio solution generated in the repository
root may place the executable under `x64/Release/substrings.exe` instead.

## Usage

```text
substrings [options] <file>
```

The file must be an existing regular file. In most cases only the path is
needed; all other options have defaults. The full option list is available with
`substrings --help` (this prints the help and exits with status 1 in the current
build):

```powershell
substrings --help
```

| Option | Default | Meaning |
|---|---|---|
| positional `input` | - | File to scan. Must be a regular file. |
| `-t, --top N` | 30 | Maximum number of result sequences to print. Must be 1-4294967295. |
| `-m, --min N` | 15 | Minimum window length. The validated minimum is 7, despite the help text saying `6 < x`; `--min 6` is rejected. |
| `-x, --max N` | 30 | Maximum window length. Must be at least `--min` and at most 4294967295. |
| `-k, --skip N` | 3 | Probe only window lengths divisible by `N`. Must be at least 1. |
| `-d, --drop N` | 1 | In fast mode, do not accumulate keys with at most `N` occurrences in a chunk. `0` keeps every key and also disables map truncation. |
| `-a, --ascii` | off | Keep only windows made entirely of bytes 0-127. |
| `-f, --nofilter` | off | Disable the entropy prefilter. |
| `-e, --exact` | off | Exact mode: implies `--skip 1`, `--drop 0` and `--nofilter`. Explicitly passing a conflicting `--skip` or `--drop` is an error. |
| `-s, --scale N` | 0 | Chunk-count multiplier. `0` lets the tool choose it from file size and RAM. Larger values mean more, smaller chunks and more parallel work. |
| `--io-policy P` | auto | `auto`, `parallel` or `sequential`. |
| `--stats` | off | Add detailed run statistics to the summary. |
| `-q, --quiet` | off | Suppress progress and run reports; print only results. |
| `--no-progress` | off | Do not print the progress indicator. |

Invalid arguments or a missing file print the help text and exit with status 1.
Runtime failures (for example an unreadable file) exit with status 2. A normal
successful run exits with 0.

### Exact mode nuances

`--exact` means exact counts, not "return every sequence":

- every window length is probed;
- every occurrence is counted, including singletons;
- the entropy filter is off;
- the merged key map is never truncated, so memory usage can grow until the
  process runs out of RAM;
- near-duplicate suppression compares only accepted candidates, so more
  distinct sequences can survive than in fast mode.

Because exact mode keeps every candidate, it is much slower and more memory
hungry than the default. On a very large file with many distinct windows, use
it only when the machine has enough RAM.

Passing `--drop 0 --skip 1 --nofilter` without `--exact` gives exact counts but
still uses the fast-mode suppression rule, so prefer `--exact` when the count
semantics matter.

### I/O policy

- `parallel` - best for SSD/NVMe. Several independent readers each own a
  contiguous chunk range; workers process chunks without a shared I/O lock.
  With few chunks this can degenerate to a single stream.
- `sequential` - best for HDD. One reader reads chunks in file order into a
  bounded prefetch queue while workers process them.
- `auto` - detects whether the file is on a rotational device and chooses
  `sequential` for rotational or unknown media and `parallel` for non-rotational
  media. Detection is not available on every platform, so `auto` may fall back
  to `sequential`.

Forcing `parallel` on a mechanical disk can make performance worse because of
extra seeks.

### Examples

Basic scan, default fast mode:

```powershell
substrings crash.dmp
```

ASCII-only scan with a wider length range:

```powershell
substrings --ascii --min 10 --max 40 --skip 2 crash.dmp
```

Exact counts, slower:

```powershell
substrings --exact --min 7 --max 12 crash.dmp
```

Tuned for an SSD with more parallel chunk work:

```powershell
substrings --top 100 --min 10 --max 50 --skip 2 --scale 16 --io-policy parallel crash.dmp
```

Tuned for a mechanical disk, with lower memory pressure:

```powershell
substrings --top 100 --min 15 --max 30 --drop 3 --scale 1 --io-policy sequential crash.dmp
```

Save only the results, keeping progress messages out of the file:

```powershell
substrings crash.dmp > results.txt
```

### Performance and memory

The default worker count is the number of logical processors of the
performance cores, not the total hardware thread count, so efficiency cores do
not inflate it. It is not exposed as a command-line option; the CMake option
`-DSUBSTRINGS_THREADS_MULT=<n>` changes the default at configuration time.

The chunk count is derived from the machine's performance cores and `--scale`
(with a RAM/file-size heuristic when `--scale` is 0), not from the worker count,
so changing `--scale` changes both scheduling and fast-mode candidate retention.

The tool budgets roughly two thirds of physical RAM for live chunk maps and the
merged map. If memory is still tight, reduce the length range, raise `--skip`,
raise `--drop`, or lower `--scale`. Exact mode bypasses these safeguards.

## Tests and benchmarks

The tests are not built by default. Enable `SUBSTRINGS_BUILD_TESTS=ON` and build
the separate Release target:

```powershell
cmake -S . -B build-tests-release -DSUBSTRINGS_BUILD_TESTS=ON
cmake --build build-tests-release --config Release --target substrings_tests
ctest --test-dir build-tests-release/substrings -C Release --output-on-failure
```

The benchmark target and its separate command-line options are documented in
[`substrings/tests/README.md`](substrings/tests/README.md), including the data
generators, I/O comparisons and thread-scaling sweeps.

## Limitations

- Fast mode is approximate by design: counts can be undercounted and the top
  list can miss sequences that are globally frequent but rare within individual
  chunks.
- The tool counts byte windows, not decoded text. It does not understand
  Unicode, encodings or word boundaries.
- There is no regex or wildcard search; it finds repeated byte sequences.
- `--exact` can consume a large amount of memory on files with many distinct
  windows.
- The result is deduplicated by similarity, so it is a list of representative
  sequences rather than every distinct occurrence pattern.

## License

MIT. See [`LICENSE`](LICENSE).
