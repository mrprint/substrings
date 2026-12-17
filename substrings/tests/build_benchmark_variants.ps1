# Build separate benchmark variants with different compiler flags.
# Run from the repository root:
#   .\substrings\tests\build_benchmark_variants.ps1
#
# The variants are:
#   o2      - /O2 only, no AVX2, no IPO
#   avx2    - /O2 /Ob2 /Oi /arch:AVX2, no IPO
#   ipo     - /O2 /Ob2 /Oi, IPO, no AVX2
#   default - /O2 /Ob2 /Oi /arch:AVX2, IPO

param(
    [string] $VcpkgRoot = "",
    [string] $BuildRoot = "build-bench-variants"
)

$ErrorActionPreference = "Stop"

$prefix = ""
if ($VcpkgRoot) {
    $prefix = Join-Path $VcpkgRoot "installed/x64-windows-static-md"
}

$variants = @(
    @{ Name = "o2";      Optimization = "o2";   Avx2 = "OFF"; Ipo = "OFF" },
    @{ Name = "avx2";    Optimization = "full"; Avx2 = "ON";  Ipo = "OFF" },
    @{ Name = "ipo";     Optimization = "full"; Avx2 = "OFF"; Ipo = "ON"  },
    @{ Name = "default"; Optimization = "full"; Avx2 = "ON";  Ipo = "ON"  }
)

foreach ($variant in $variants) {
    $dir = Join-Path $BuildRoot $variant.Name

    Write-Host "== $($variant.Name): $dir =="

    $cmakeArgs = @(
        "-S", ".",
        "-B", $dir,
        "-DSUBSTRINGS_BUILD_TESTS=ON",
        "-DSUBSTRINGS_BENCH_OPTIMIZATION=$($variant.Optimization)",
        "-DSUBSTRINGS_BENCH_AVX2=$($variant.Avx2)",
        "-DSUBSTRINGS_BENCH_IPO=$($variant.Ipo)"
    )
    if ($prefix) {
        $cmakeArgs += "-DCMAKE_PREFIX_PATH=$prefix"
    }
    cmake @cmakeArgs

    cmake --build $dir --config Release --target substrings_benchmarks

    $exe = Join-Path $dir "substrings/tests/Release/substrings_benchmarks.exe"
    Write-Host "Built: $exe"
}
