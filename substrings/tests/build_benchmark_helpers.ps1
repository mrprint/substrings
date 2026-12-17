# Build command-line helpers used by the benchmark scripts.
# Run from the repository root or directly from the script path:
#   .\substrings\tests\build_benchmark_helpers.ps1
#
# The helpers are:
#   genfile  - deterministic benchmark data generator;
#   disktype - reports whether a path is on a rotational device.
param(
    [string] $SourceRoot = '',
    [string] $BuildRoot = '',
    [string] $StageRoot = '',
    [string] $Generator = ''
)

$ErrorActionPreference = 'Stop'

$testsDir = $PSScriptRoot
if ($SourceRoot -eq '') {
    $SourceRoot = Split-Path -Parent (Split-Path -Parent $testsDir)
}
if (-not (Test-Path -LiteralPath (Join-Path $SourceRoot 'CMakeLists.txt'))) {
    throw "source tree not found: $SourceRoot (pass -SourceRoot)"
}

$helperProject = Join-Path $testsDir 'benchmark_helpers'
if (-not (Test-Path -LiteralPath (Join-Path $helperProject 'CMakeLists.txt'))) {
    throw "benchmark helper project not found: $helperProject"
}

if ($BuildRoot -eq '') {
    $BuildRoot = Join-Path $SourceRoot 'build-bench-helpers'
}

$cmakeArgs = @(
    '-S', $helperProject,
    '-B', $BuildRoot,
    "-DSUBSTRINGS_SRC=$SourceRoot/substrings"
)
if ($Generator -ne '') {
    $cmakeArgs += @('-G', $Generator)
}

cmake @cmakeArgs
if ($LASTEXITCODE -ne 0) { throw 'helper configure failed' }

cmake --build $BuildRoot --config Release
if ($LASTEXITCODE -ne 0) { throw 'helper build failed' }

$genfile = Join-Path $BuildRoot 'Release\genfile.exe'
$disktype = Join-Path $BuildRoot 'Release\disktype.exe'

if (Test-Path -LiteralPath $genfile) {
    Write-Host "built: $genfile"
}
if (Test-Path -LiteralPath $disktype) {
    Write-Host "built: $disktype"
}

if ($StageRoot -ne '') {
    New-Item -ItemType Directory -Force $StageRoot | Out-Null
    foreach ($exe in @($genfile, $disktype)) {
        if (Test-Path -LiteralPath $exe) {
            Copy-Item $exe (Join-Path $StageRoot (Split-Path -Leaf $exe)) -Force
            Write-Host "staged: $(Join-Path $StageRoot (Split-Path -Leaf $exe))"
        }
    }
}
