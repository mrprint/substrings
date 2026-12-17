# Shared helpers for the benchmark runners under substrings/tests.
# Dot-sourced by run_benchmark_*.ps1. Paths are derived from this folder, so
# the runners do not depend on a fixed test-data folder or drive.

$ErrorActionPreference = 'Stop'

if (-not $BenchTestsDir) {
    $BenchTestsDir = $PSScriptRoot
}
if (-not $BenchProjectRoot) {
    $BenchProjectRoot = Split-Path -Parent (Split-Path -Parent $BenchTestsDir)
}
if (-not $BenchDataDir) {
    $BenchDataDir = Join-Path $BenchTestsDir 'data'
}
if (-not $BenchDataCpuDir) {
    $BenchDataCpuDir = Join-Path $BenchDataDir 'benchmarks'
}
if (-not $BenchResultsDir) {
    $BenchResultsDir = Join-Path $BenchTestsDir 'results'
}
if (-not $BenchRawDir) {
    $BenchRawDir = Join-Path $BenchResultsDir 'raw'
}
if (-not $BenchBuildRoot) {
    $BenchBuildRoot = Join-Path $BenchProjectRoot 'build-bench-variants'
}
if (-not $BenchVariantRoot) {
    $BenchVariantRoot = Join-Path $BenchBuildRoot 'variants'
}
if (-not $BenchGenerator) {
    $BenchGenerator = Join-Path $BenchTestsDir 'generate_benchmark_data.py'
}
if (-not $BenchBuildScript) {
    $BenchBuildScript = Join-Path $BenchTestsDir 'build_benchmark_variants.ps1'
}
if (-not $BenchHelperBuildScript) {
    $BenchHelperBuildScript = Join-Path $BenchTestsDir 'build_benchmark_helpers.ps1'
}
if (-not $BenchKnownBuilds) {
    $BenchKnownBuilds = @(
        'default', 'clangcl',
        'o2', 'clangcl_o2',
        'avx2', 'clangcl_avx2',
        'ipo', 'clangcl_ipo'
    )
}

$BenchInv = [System.Globalization.CultureInfo]::InvariantCulture

function Ensure-BenchDir([string] $Path)
{
    if (-not (Test-Path -LiteralPath $Path)) {
        New-Item -ItemType Directory -Force -Path $Path | Out-Null
    }
}

function Get-BenchPython()
{
    foreach ($name in @('python', 'py')) {
        if (Get-Command $name -ErrorAction SilentlyContinue) {
            return $name
        }
    }

    throw 'Python is required to generate benchmark data'
}

function Ensure-BenchmarkCpuData([int] $CpuMB, [string] $DataDir = '')
{
    if ($DataDir -eq '') {
        $DataDir = $BenchDataCpuDir
    }

    Ensure-BenchDir $DataDir

    $python = Get-BenchPython
    Write-Host "[prepare] generating ${CpuMB} MiB CPU benchmark data in $DataDir"
    & $python $BenchGenerator '--cpu-mb' ([string] $CpuMB) '--data-dir' $DataDir

    if ($LASTEXITCODE -ne 0) {
        throw "benchmark data generation failed (exit $LASTEXITCODE)"
    }
}

function Get-BenchExe([string] $Variant)
{
    $candidates = @(
        (Join-Path $BenchVariantRoot "$Variant\substrings_benchmarks.exe")
    )

    if ($Variant -like 'clangcl*') {
        $candidates += (Join-Path $BenchBuildRoot "llvm-$Variant\Release\substrings_benchmarks.exe")
    }

    $candidates += (Join-Path $BenchBuildRoot "$Variant\substrings\tests\Release\substrings_benchmarks.exe")

    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate) {
            return $candidate
        }
    }

    return $candidates[0]
}

function ConvertTo-StringList([object[]] $Values)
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

function ConvertTo-FactorList([object[]] $Values)
{
    $factors = @()

    foreach ($value in $Values) {
        if ($value -is [double] -or $value -is [int]) {
            $factors += [double] $value
            continue
        }

        foreach ($token in ($value -split '[,;]')) {
            if ($token.Trim() -eq '') {
                continue
            }

            $factors += [double] $token.Trim()
        }
    }

    foreach ($factor in $factors) {
        if ($factor -le 0) {
            throw "multiples must be positive (got $factor); write them with a dot: 0.5,1,2"
        }
    }

    return $factors
}

function Format-BenchFactor([double] $Value)
{
    return $Value.ToString('0.###', $BenchInv)
}

function Format-BenchFactorList([object[]] $Values)
{
    return (($Values | ForEach-Object { Format-BenchFactor ([double] $_) }) -join ',')
}

function Invoke-Benchmark
{
    param(
        [string]    $Exe,
        [string[]]  $Arguments,
        [hashtable] $Meta,
        [string]    $RawName
    )

    Ensure-BenchDir $BenchRawDir

    $output = & $Exe @Arguments 2>&1 | Out-String
    $code = $LASTEXITCODE

    $rawPath = Join-Path $BenchRawDir ($RawName + '.txt')
    Set-Content -LiteralPath $rawPath -Value $output -Encoding UTF8

    if ($code -ne 0) {
        Write-Warning ("benchmark failed (exit $code): " + $Exe + " " + ($Arguments -join ' '))
        return @()
    }

    $rows = @()
    foreach ($line in ($output -split "`r?`n")) {
        if ($line -notmatch 'n=\d+.*min_ms=') {
            continue
        }

        $m = [regex]::Match(
            $line,
            'n=(?<n>\d+).*?min_ms=(?<min>[0-9.]+)\s+median_ms=(?<med>[0-9.]+)\s+max_ms=(?<max>[0-9.]+)\s+mean_ms=(?<mean>[0-9.]+)(?:.*?extra=(?<extra>\d+))?(?:.*?median_mb_s=(?<mb>[0-9.]+))?'
        )
        if (-not $m.Success) {
            continue
        }

        $label = $line.Substring(0, $m.Index).Trim()

        $throughput = ''
        if ($m.Groups['mb'].Success) {
            $throughput = ([double] $m.Groups['mb'].Value).ToString('0.00', $BenchInv)
        }

        $extra = ''
        if ($m.Groups['extra'].Success) {
            $extra = $m.Groups['extra'].Value
        }

        $threads = ''
        $threadMatch = [regex]::Match($line, 'threads=(\d+)')
        if ($threadMatch.Success) {
            $threads = $threadMatch.Groups[1].Value
        }

        $workers = ''
        $workersMatch = [regex]::Match($line, ' workers=(\d+)')
        if ($workersMatch.Success) {
            $workers = $workersMatch.Groups[1].Value
        }

        $streams = ''
        $streamsMatch = [regex]::Match($line, ' streams=(\d+)')
        if ($streamsMatch.Success) {
            $streams = $streamsMatch.Groups[1].Value
        }

        $workersEff = ''
        $workersEffMatch = [regex]::Match($line, ' workers_eff=(\d+)')
        if ($workersEffMatch.Success) {
            $workersEff = $workersEffMatch.Groups[1].Value
        }

        $streamsEff = ''
        $streamsEffMatch = [regex]::Match($line, ' streams_eff=(\d+)')
        if ($streamsEffMatch.Success) {
            $streamsEff = $streamsEffMatch.Groups[1].Value
        }

        $wmult = ''
        $wmultMatch = [regex]::Match($line, ' wmult=([0-9.]+)')
        if ($wmultMatch.Success) {
            $wmult = $wmultMatch.Groups[1].Value
        }

        $smult = ''
        $smultMatch = [regex]::Match($line, ' smult=([0-9.]+)')
        if ($smultMatch.Success) {
            $smult = $smultMatch.Groups[1].Value
        }

        $cpuBase = ''
        $cpuBaseMatch = [regex]::Match($line, ' base=(\d+)')
        if ($cpuBaseMatch.Success) {
            $cpuBase = $cpuBaseMatch.Groups[1].Value
        }

        $hwLogical = ''
        $hwLogicalMatch = [regex]::Match($line, ' hw_logical=(\d+)')
        if ($hwLogicalMatch.Success) {
            $hwLogical = $hwLogicalMatch.Groups[1].Value
        }

        $hwCores = ''
        $hwCoresMatch = [regex]::Match($line, ' hw_cores=(\d+)')
        if ($hwCoresMatch.Success) {
            $hwCores = $hwCoresMatch.Groups[1].Value
        }

        $hybrid = ''
        $hybridMatch = [regex]::Match($line, ' hybrid=([01])')
        if ($hybridMatch.Success) {
            $hybrid = $hybridMatch.Groups[1].Value
        }

        $defaultWorkers = ''
        $defaultWorkersMatch = [regex]::Match($line, ' default_workers=(\d+)')
        if ($defaultWorkersMatch.Success) {
            $defaultWorkers = $defaultWorkersMatch.Groups[1].Value
        }

        $chunks = ''
        $chunksMatch = [regex]::Match($line, ' chunks=(\d+)')
        if ($chunksMatch.Success) {
            $chunks = $chunksMatch.Groups[1].Value
        }

        $device = ''
        $deviceMatch = [regex]::Match($line, ' device=(\w+)')
        if ($deviceMatch.Success) {
            $device = $deviceMatch.Groups[1].Value
        }

        $policy = ''
        $policyMatch = [regex]::Match($line, ' policy=(\w+)')
        if ($policyMatch.Success) {
            $policy = $policyMatch.Groups[1].Value
        }

        $keys = ''
        $keysMatch = [regex]::Match($line, ' keys=(\d+)')
        if ($keysMatch.Success) {
            $keys = $keysMatch.Groups[1].Value
        }

        $rows += [pscustomobject] @{
            phase           = $Meta.phase
            disk            = $Meta.disk
            build           = $Meta.build
            case            = $Meta.case
            test            = $label
            file            = $Meta.file
            bytes           = [int64] $m.Groups['n'].Value
            threads         = $threads
            workers         = $workers
            streams         = $streams
            wmult           = $wmult
            smult           = $smult
            workers_eff     = $workersEff
            streams_eff     = $streamsEff
            chunks          = $chunks
            cpu_base        = $cpuBase
            hw_logical      = $hwLogical
            hw_cores        = $hwCores
            hybrid          = $hybrid
            default_workers = $defaultWorkers
            device          = $device
            policy          = $policy
            keys            = $keys
            round           = $Meta.round
            note            = $Meta.note
            min_ms          = ([double] $m.Groups['min'].Value).ToString('0.000', $BenchInv)
            median_ms       = ([double] $m.Groups['med'].Value).ToString('0.000', $BenchInv)
            max_ms          = ([double] $m.Groups['max'].Value).ToString('0.000', $BenchInv)
            mean_ms         = ([double] $m.Groups['mean'].Value).ToString('0.000', $BenchInv)
            throughput_mb_s = $throughput
            extra           = $extra
            raw             = $line
        }
    }

    return $rows
}

function Save-BenchmarkResults([object[]] $Rows, [string] $Path)
{
    Ensure-BenchDir (Split-Path -Parent $Path)

    if ($Rows.Count -eq 0) {
        Write-Warning "no result rows for $Path"
        return
    }

    $Rows | Sort-Object phase, disk, case, build, test, round, threads, workers, streams |
        Export-Csv -LiteralPath $Path -NoTypeInformation -Encoding UTF8
}

function Get-SelectedBenchBuilds([string[]] $Builds)
{
    $Builds = ConvertTo-StringList $Builds

    if ($Builds.Count -eq 0) {
        foreach ($build in $BenchKnownBuilds) {
            if (Test-Path -LiteralPath (Get-BenchExe $build)) {
                $Builds += $build
            }
        }
    }

    if ($Builds.Count -eq 0) {
        throw 'no benchmark variants found; run tests\build_benchmark_variants.ps1 or substrings_bench\scripts\build_variants.ps1 first'
    }

    foreach ($build in $Builds) {
        $exePath = Get-BenchExe $build
        if (-not (Test-Path -LiteralPath $exePath)) {
            throw "missing benchmark variant: $exePath"
        }
    }

    return $Builds
}

function Get-CpuBenchmarkRows
{
    param(
        [int]      $Repeat = 3,
        [int]      $CpuMB = 12,
        [string[]] $Builds = @(),
        [string]   $DataDir = '',
        [string]   $DiskLabel = 'local',
        [switch]   $GenerateData
    )

    $Builds = Get-SelectedBenchBuilds $Builds

    if ($DataDir -eq '') {
        $DataDir = $BenchDataCpuDir
    }

    $files = @(
        "uniform8_${CpuMB}mb.bin",
        "random_${CpuMB}mb.bin"
    )

    $missing = $false
    foreach ($file in $files) {
        if (-not (Test-Path -LiteralPath (Join-Path $DataDir $file))) {
            $missing = $true
        }
    }

    if ($missing -and $GenerateData) {
        Ensure-BenchmarkCpuData $CpuMB $DataDir
    }

    foreach ($file in $files) {
        $path = Join-Path $DataDir $file
        if (-not (Test-Path -LiteralPath $path)) {
            throw "missing CPU data: $path"
        }
    }

    $modes = @('process', 'concurrent', 'entropy')
    $allRows = @()

    for ($round = 1; $round -le 2; $round++) {
        $order = @($Builds)
        if ($round -eq 2) {
            [array]::Reverse($order)
        }

        foreach ($file in $files) {
            $filePath = Join-Path $DataDir $file
            $base = [System.IO.Path]::GetFileNameWithoutExtension($file)

            foreach ($mode in $modes) {
                foreach ($build in $order) {
                    $exe = Get-BenchExe $build
                    $args = @(
                        '--mode', $mode,
                        '--file', $filePath,
                        '--min', '6',
                        '--max', '10',
                        '--skip', '3',
                        '--top', '100',
                        '--repeat', "$Repeat",
                        '--quiet'
                    )

                    if ($mode -eq 'concurrent') {
                        $args += @('--io-policy', 'parallel', '--cache', 'warm')
                    }

                    $rawName = "cpu_${build}_${base}_${mode}_r${round}"
                    Write-Host "[cpu] round=$round build=$build mode=$mode file=$file"

                    $note = 'in-memory'
                    if ($mode -eq 'concurrent') {
                        $note = 'warm-cache'
                    }

                    $meta = @{
                        phase = 'cpu'
                        disk  = $DiskLabel
                        build = $build
                        case  = $mode
                        file  = $file
                        round = $round
                        note  = $note
                    }

                    $allRows += Invoke-Benchmark -Exe $exe -Arguments $args -Meta $meta -RawName $rawName
                }
            }
        }
    }

    return $allRows
}

function Get-WarmThreadsBenchmarkRows
{
    param(
        [object[]] $WorkersMult = @('0.25,0.5,1,1.5,2,3'),
        [object[]] $StreamsMult = @('0.25,0.5,1,2'),
        [int[]]    $Workers = @(),
        [int[]]    $Streams = @(),
        [string[]] $Policies = @('parallel', 'sequential'),
        [string[]] $Builds = @(),
        [int]      $Repeat = 3,
        [int]      $WarmMB = 12,
        [string]   $DataDir = '',
        [string]   $DiskLabel = 'local',
        [string]   $RawPrefix = 'threads_warm',
        [switch]   $GenerateData
    )

    $Builds = Get-SelectedBenchBuilds $Builds
    $Policies = ConvertTo-StringList $Policies
    $WorkersMult = ConvertTo-FactorList $WorkersMult
    $StreamsMult = ConvertTo-FactorList $StreamsMult

    if ($DataDir -eq '') {
        $DataDir = $BenchDataCpuDir
    }

    $warmFile = Join-Path $DataDir "uniform8_${WarmMB}mb.bin"
    if (-not (Test-Path -LiteralPath $warmFile) -and $GenerateData) {
        Ensure-BenchmarkCpuData $WarmMB $DataDir
    }
    if (-not (Test-Path -LiteralPath $warmFile)) {
        throw "missing warm CPU data: $warmFile"
    }

    $planArgs = @()
    $planNote = ''

    if ($Workers.Count -gt 0) {
        $planArgs += @('--workers-list', ($Workers -join ','))
        $planNote += "workers=$($Workers -join ',')"
    } else {
        $planArgs += @('--workers-mult', (Format-BenchFactorList $WorkersMult))
        $planNote += "wmult=$(Format-BenchFactorList $WorkersMult)"
    }

    if ($Streams.Count -gt 0) {
        $planArgs += @('--io-streams-list', ($Streams -join ','))
        $planNote += " streams=$($Streams -join ',')"
    } else {
        $planArgs += @('--io-streams-mult', (Format-BenchFactorList $StreamsMult))
        $planNote += " smult=$(Format-BenchFactorList $StreamsMult)"
    }

    $warmRows = if ($Workers.Count -gt 0) { $Workers.Count } else { $WorkersMult.Count }
    $warmCols = if ($Streams.Count -gt 0) { $Streams.Count } else { $StreamsMult.Count }
    $allRows = @()

    foreach ($build in $Builds) {
        $exe = Get-BenchExe $build

        foreach ($policy in $Policies) {
            $benchArgs = @(
                '--mode', 'thread_matrix',
                '--file', $warmFile,
                '--min', '6',
                '--max', '10',
                '--skip', '3',
                '--top', '100',
                '--repeat', "$Repeat",
                '--cache', 'warm',
                '--io-policy', $policy
            ) + $planArgs + @('--quiet')

            $rawName = "${RawPrefix}_${build}_$policy"
            Write-Host "[threads] warm sweep: $build policy=$policy grid=${warmRows}x${warmCols} ($planNote)"

            $meta = @{
                phase = 'warm'
                disk  = $DiskLabel
                build = $build
                case  = "thread_matrix-$policy"
                file  = [System.IO.Path]::GetFileName($warmFile)
                round = 1
                note  = $planNote
            }

            $allRows += Invoke-Benchmark -Exe $exe -Arguments $benchArgs -Meta $meta -RawName $rawName
        }
    }

    return $allRows
}
