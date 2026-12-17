# Warm thread-matrix benchmark for process_c().
#
# This is the path-independent part of the old run_threads.ps1: it sweeps CPU
# workers and input streams against a file kept in the system cache. The cold
# C:/E: device sweep is not ported because it intentionally measures fixed
# physical drives.
#
# Usage:
#   .\substrings\tests\run_benchmark_threads.ps1
#   .\substrings\tests\run_benchmark_threads.ps1 -GenerateData
#   .\substrings\tests\run_benchmark_threads.ps1 -WorkersMult 1,2 -StreamsMult 1
param(
    # Multiples of x1, the logical processors of the performance cores.
    [object[]] $WorkersMult = @('0.25,0.5,1,1.5,2,3'),
    [object[]] $StreamsMult = @('0.25,0.5,1,2'),
    # Absolute counts instead of multiples; they win when both are given.
    [int[]]    $Workers = @(),
    [int[]]    $Streams = @(),
    [string[]] $Policies = @('parallel', 'sequential'),
    [string[]] $Builds = @(),
    [int]      $Repeat = 3,
    [int]      $WarmMB = 12,
    [string]   $DataDir = '',
    [string]   $Output = '',
    [switch]   $GenerateData
)

. (Join-Path $PSScriptRoot 'benchmark_common.ps1')

$rows = Get-WarmThreadsBenchmarkRows `
    -WorkersMult $WorkersMult `
    -StreamsMult $StreamsMult `
    -Workers $Workers `
    -Streams $Streams `
    -Policies $Policies `
    -Builds $Builds `
    -Repeat $Repeat `
    -WarmMB $WarmMB `
    -DataDir $DataDir `
    -DiskLabel 'local' `
    -RawPrefix 'threads_warm' `
    -GenerateData:$GenerateData

if ($Output -eq '') {
    $Output = Join-Path $BenchResultsDir 'threads_results.csv'
}

Save-BenchmarkResults $rows $Output
Write-Host "wrote $Output ($($rows.Count) rows)"
