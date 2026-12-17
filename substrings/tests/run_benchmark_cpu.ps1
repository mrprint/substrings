# CPU-bound benchmark comparing build variants against repository-local data.
#
# This is the path-independent part of the old substrings_bench CPU phase. The
# shared implementation lives in benchmark_common.ps1; this file only supplies
# repository-local defaults and writes the CSV.
#
# Usage:
#   .\substrings\tests\run_benchmark_cpu.ps1
#   .\substrings\tests\run_benchmark_cpu.ps1 -GenerateData
#   .\substrings\tests\run_benchmark_cpu.ps1 -Builds default,ipo
param(
    [int]      $Repeat = 3,
    [int]      $CpuMB = 12,
    [string[]] $Builds = @(),
    [string]   $DataDir = '',
    [string]   $Output = '',
    [switch]   $GenerateData
)

. (Join-Path $PSScriptRoot 'benchmark_common.ps1')

$rows = Get-CpuBenchmarkRows `
    -Repeat $Repeat `
    -CpuMB $CpuMB `
    -Builds $Builds `
    -DataDir $DataDir `
    -DiskLabel 'local' `
    -GenerateData:$GenerateData

if ($Output -eq '') {
    $Output = Join-Path $BenchResultsDir 'cpu_results.csv'
}

Save-BenchmarkResults $rows $Output
Write-Host "wrote $Output ($($rows.Count) rows)"
