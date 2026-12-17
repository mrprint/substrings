# Build separate benchmark variants with different compiler flags.
# Run from the repository root or directly from the script path:
#   .\substrings\tests\build_benchmark_variants.ps1
#
# The MSVC variants are:
#   o2      - /O2 only, no AVX2, no IPO
#   avx2    - /O2 /Ob2 /Oi /arch:AVX2, no IPO
#   ipo     - /O2 /Ob2 /Oi, IPO, no AVX2
#   default - /O2 /Ob2 /Oi /arch:AVX2, IPO
#
# The LLVM variants are built only with -BuildLlvm or an explicit -Variants
# list. They use tests/benchmark_clang/CMakeLists.txt, which builds the same
# benchmark sources with clang-cl and the C++23 <generator> header.
param(
    [string]   $SourceRoot = '',
    [string]   $VcpkgRoot = '',
    [string]   $BuildRoot = '',
    [string]   $StageRoot = '',
    [string[]] $Variants = @(),
    [string]   $ThreadsMult = '',
    [string]   $Generator = '',
    [switch]   $BuildLlvm
)

$ErrorActionPreference = 'Stop'

$testsDir = $PSScriptRoot
if ($SourceRoot -eq '') {
    $SourceRoot = Split-Path -Parent (Split-Path -Parent $testsDir)
}
if (-not (Test-Path -LiteralPath (Join-Path $SourceRoot 'CMakeLists.txt'))) {
    throw "source tree not found: $SourceRoot (pass -SourceRoot)"
}

if ($BuildRoot -eq '') {
    $BuildRoot = Join-Path $SourceRoot 'build-bench-variants'
}
if ($StageRoot -eq '') {
    $StageRoot = Join-Path $BuildRoot 'variants'
}

$prefix = ''
if ($VcpkgRoot) {
    $prefix = Join-Path $VcpkgRoot 'installed/x64-windows-static-md'
}

$msvcVariants = @{
    'o2'      = @{ Name = 'o2';      Optimization = 'o2';   Avx2 = 'OFF'; Ipo = 'OFF'; Config = 'Release' }
    'avx2'    = @{ Name = 'avx2';    Optimization = 'full'; Avx2 = 'ON';  Ipo = 'OFF'; Config = 'Release' }
    'ipo'     = @{ Name = 'ipo';     Optimization = 'full'; Avx2 = 'OFF'; Ipo = 'ON';  Config = 'Release' }
    'default' = @{ Name = 'default'; Optimization = 'full'; Avx2 = 'ON';  Ipo = 'ON';  Config = 'Release' }
}

$llvmVariants = @{
    'clangcl'       = @{ Name = 'clangcl';       Opt = 'full'; Avx2 = 'ON';  Ipo = 'ON';  Config = 'Release' }
    'clangcl_o2'    = @{ Name = 'clangcl_o2';    Opt = 'o2';   Avx2 = 'OFF'; Ipo = 'OFF'; Config = 'Release' }
    'clangcl_avx2'  = @{ Name = 'clangcl_avx2';  Opt = 'full'; Avx2 = 'ON';  Ipo = 'OFF'; Config = 'Release' }
    'clangcl_ipo'   = @{ Name = 'clangcl_ipo';   Opt = 'full'; Avx2 = 'OFF'; Ipo = 'ON';  Config = 'Release' }
}

function Split-ParamList([string[]] $Values)
{
    $items = @()

    foreach ($value in $Values) {
        foreach ($token in ($value -split '[,;]')) {
            if ($token.Trim() -ne '') {
                $items += $token.Trim()
            }
        }
    }

    return $items
}

$Variants = Split-ParamList $Variants

if ($Variants.Count -eq 0) {
    $Variants = @('default', 'o2', 'avx2', 'ipo')
    if ($BuildLlvm) {
        $Variants += @('clangcl', 'clangcl_o2', 'clangcl_avx2', 'clangcl_ipo')
    }
}

function Stage-BenchExe([string] $SourceExe, [string] $Name)
{
    if (-not (Test-Path -LiteralPath $SourceExe)) {
        throw "missing built exe: $SourceExe"
    }

    $outDir = Join-Path $StageRoot $Name
    New-Item -ItemType Directory -Force $outDir | Out-Null
    Copy-Item $SourceExe (Join-Path $outDir 'substrings_benchmarks.exe') -Force
    Write-Host "staged: $outDir\substrings_benchmarks.exe"
}

foreach ($variantName in $Variants) {
    if ($msvcVariants.ContainsKey($variantName)) {
        $variant = $msvcVariants[$variantName]
        $dir = Join-Path $BuildRoot $variant.Name

        Write-Host "== $($variant.Name): $dir =="

        $cmakeArgs = @(
            '-S', $SourceRoot,
            '-B', $dir,
            '-DSUBSTRINGS_BUILD_TESTS=ON',
            '-DSUBSTRINGS_BENCH_THREADSPLIT=ON',
            "-DSUBSTRINGS_BENCH_OPTIMIZATION=$($variant.Optimization)",
            "-DSUBSTRINGS_BENCH_AVX2=$($variant.Avx2)",
            "-DSUBSTRINGS_BENCH_IPO=$($variant.Ipo)",
            "-DSUBSTRINGS_THREADS_MULT=$ThreadsMult"
        )
        if ($Generator -ne '') {
            $cmakeArgs += @('-G', $Generator)
        }
        if ($prefix) {
            $cmakeArgs += "-DCMAKE_PREFIX_PATH=$prefix"
        }

        cmake @cmakeArgs
        if ($LASTEXITCODE -ne 0) { throw "configure failed for $($variant.Name)" }

        cmake --build $dir --config $variant.Config --target substrings_benchmarks
        if ($LASTEXITCODE -ne 0) { throw "build failed for $($variant.Name)" }

        Stage-BenchExe (Join-Path $dir "substrings/tests/$($variant.Config)/substrings_benchmarks.exe") $variant.Name
        continue
    }

    if ($llvmVariants.ContainsKey($variantName)) {
        $variant = $llvmVariants[$variantName]
        $llvmProject = Join-Path $testsDir 'benchmark_clang'
        if (-not (Test-Path -LiteralPath (Join-Path $llvmProject 'CMakeLists.txt'))) {
            throw "LLVM benchmark project not found: $llvmProject"
        }

        $dir = Join-Path $BuildRoot "llvm-$($variant.Name)"
        Write-Host "== $($variant.Name): $dir =="

        $cmakeArgs = @(
            '-S', $llvmProject,
            '-B', $dir,
            '-A', 'x64',
            '-T', 'ClangCL',
            "-DSUBSTRINGS_SRC=$SourceRoot/substrings",
            '-DSUBSTRINGS_LLVM_THREADSPLIT=ON',
            "-DSUBSTRINGS_LLVM_OPT=$($variant.Opt)",
            "-DSUBSTRINGS_LLVM_AVX2=$($variant.Avx2)",
            "-DSUBSTRINGS_LLVM_IPO=$($variant.Ipo)",
            "-DSUBSTRINGS_LLVM_THREADS_MULT=$ThreadsMult"
        )
        if ($Generator -ne '') {
            $cmakeArgs += @('-G', $Generator)
        }

        cmake @cmakeArgs
        if ($LASTEXITCODE -ne 0) { throw "configure failed for $($variant.Name)" }

        cmake --build $dir --config $variant.Config --target substrings_benchmarks
        if ($LASTEXITCODE -ne 0) { throw "build failed for $($variant.Name)" }

        Stage-BenchExe (Join-Path $dir "$($variant.Config)/substrings_benchmarks.exe") $variant.Name
        continue
    }

    throw "unknown benchmark variant: $variantName"
}
