# Summarize substrings/tests/results/threads_results.csv.
#
# Every thread count in that CSV is reported twice: as an absolute count and as
# a multiple of x1, the number of logical processors of the performance cores.
# The library default is x1 * DFLT_THREADS_MULT, so the report answers two
# questions per (phase, disk, build, policy) group:
#   * which worker multiple is fastest, x1 or x2 (the candidate defaults);
#   * how many independent input streams that worker count wants on top.
#
# Numbers are read and written with the invariant culture: the CSV stores "0.5",
# while a Russian Windows would format the same value as "0,5".
#
# Usage:
#   .\substrings\tests\analyze_benchmark_threads.ps1
#   .\substrings\tests\analyze_benchmark_threads.ps1 -Top 8
#   .\substrings\tests\analyze_benchmark_threads.ps1 -Phase warm
param(
    [string] $Csv = '',
    [int]    $Top = 5,
    [string] $Phase = 'all'
)

$ErrorActionPreference = 'Stop'

if ($Csv -eq '') {
    $Csv = Join-Path (Join-Path $PSScriptRoot 'results') 'threads_results.csv'
}
if (-not (Test-Path -LiteralPath $Csv)) {
    throw "missing $Csv (run run_benchmark_threads.ps1 first)"
}

$inv = [System.Globalization.CultureInfo]::InvariantCulture

function Format-Ms([double] $Value) { return $Value.ToString('0.0', $inv) }
function Format-Num([double] $Value, [string] $Format) { return $Value.ToString($Format, $inv) }
function Format-Mult([double] $Value) { return 'x' + $Value.ToString('0.##', $inv) }

$rows = Import-Csv -LiteralPath $Csv
$rows = $rows | Where-Object { $_.workers -ne '' }
if ($Phase -ne 'all') {
    $rows = $rows | Where-Object { $_.phase -eq $Phase }
}
if (-not $rows) {
    throw "no thread_matrix rows in $Csv"
}

foreach ($row in $rows) {
    $row | Add-Member -NotePropertyName med -NotePropertyValue ([double] $row.median_ms) -Force
    $row | Add-Member -NotePropertyName wrk -NotePropertyValue ([int] $row.workers)      -Force
    $row | Add-Member -NotePropertyName strm -NotePropertyValue ([int] $row.streams)     -Force
    $row | Add-Member -NotePropertyName wmult -NotePropertyValue `
        $(if ($row.wmult) { [double] $row.wmult } else { 0.0 }) -Force
    $row | Add-Member -NotePropertyName smult -NotePropertyValue `
        $(if ($row.smult) { [double] $row.smult } else { 0.0 }) -Force
    $row | Add-Member -NotePropertyName mbps -NotePropertyValue `
        $(if ($row.throughput_mb_s) { [double] $row.throughput_mb_s } else { 0.0 }) -Force

    $row | Add-Member -NotePropertyName wkey -NotePropertyValue (Format-Num $row.wmult '0.###') -Force
}

$groups = $rows | Group-Object phase, disk, build, policy

foreach ($group in $groups) {
    $sorted = $group.Group | Sort-Object med
    $best   = $sorted[0]
    $first  = $group.Group[0]

    $defaultWorkers = 0
    if ($first.default_workers) { $defaultWorkers = [int] $first.default_workers }

    Write-Host ''
    Write-Host "== $($group.Name) =="

    if ($first.cpu_base) {
        $defaultMult = 0.0
        if ($defaultWorkers -gt 0) { $defaultMult = $defaultWorkers / [double] [int] $first.cpu_base }
        Write-Host ("cpu            : x1=" + $first.cpu_base +
                    " logical=" + $first.hw_logical +
                    " cores=" + $first.hw_cores +
                    " hybrid=" + $first.hybrid +
                    " default_workers=" + $defaultWorkers +
                    " (" + (Format-Mult $defaultMult) + ")")
    }

    $byWorker = $group.Group | Where-Object { $_.wmult -gt 0 } |
        Group-Object wkey | ForEach-Object {
            $cell = $_.Group | Sort-Object med | Select-Object -First 1
            [pscustomobject] @{
                mult    = $cell.wmult
                workers = $cell.wrk
                streams = $cell.strm
                med     = $cell.med
                mbps    = $cell.mbps
            }
        } | Sort-Object mult

    if ($byWorker.Count -gt 1) {
        $x1 = $byWorker | Where-Object { $_.mult -eq 1 } | Select-Object -First 1
        Write-Host 'worker scaling (best stream count per multiple, ratio to x1):'
        foreach ($item in $byWorker) {
            $ratio = if ($x1 -and $x1.med -gt 0) { ' ratio=' + (Format-Num ($item.med / $x1.med) '0.00') } else { '' }
            '  ' + (Format-Mult $item.mult).PadRight(7) +
            ' workers=' + $item.workers.ToString().PadRight(3) +
            ' streams=' + $item.streams.ToString().PadRight(3) +
            ' median=' + (Format-Ms $item.med).PadLeft(9) + ' ms' +
            ' mb_s=' + (Format-Num $item.mbps '0.0').PadLeft(8) + $ratio
        }

        $x2 = $byWorker | Where-Object { $_.mult -eq 2 } | Select-Object -First 1
        if ($x1 -and $x2) {
            $winner = if ($x1.med -le $x2.med) { 'x1' } else { 'x2' }
            $gain = if ($x1.med -gt $x2.med) { $x1.med / $x2.med } else { $x2.med / $x1.med }
            Write-Host ("x1 vs x2       : " + $winner + " is " + (Format-Num $gain '0.00') + 'x faster' +
                        ' (x1 ' + (Format-Ms $x1.med) + ' ms, x2 ' + (Format-Ms $x2.med) + ' ms)')
        } else {
            Write-Host 'x1 vs x2       : the grid did not measure both x1 and x2'
        }
    }

    $cur = $null
    $curNote = ''
    if ($defaultWorkers -gt 0) {
        $isRotational = $first.device -eq 'hdd'
        $policyStreams = if ($first.policy -eq 'sequential' -or $isRotational) {
            1
        } else {
            [Math]::Min($defaultWorkers, 4)
        }
        $exact = $group.Group |
            Where-Object { $_.wrk -eq $defaultWorkers -and $_.strm -eq $policyStreams } |
            Sort-Object med | Select-Object -First 1
        if ($exact) {
            $cur = $exact
        } else {
            $cur = $group.Group |
                Where-Object { $_.wrk -eq $defaultWorkers } |
                Sort-Object med | Select-Object -First 1
            if ($cur) {
                $curNote = "  (streams=$policyStreams of the real layout was not measured;" +
                          " best of the measured stream counts is shown)"
            }
        }
    }

    if ($cur) {
        Write-Host ('current layout : workers=' + $cur.wrk + ' (' + (Format-Mult $cur.wmult) +
                    ') streams=' + $cur.strm + ' (' + (Format-Mult $cur.smult) +
                    ') median=' + (Format-Ms $cur.med) + ' ms' + $curNote)
        $gain = Format-Num ($cur.med / $best.med) '0.00'
        Write-Host ('best layout    : workers=' + $best.wrk + ' (' + (Format-Mult $best.wmult) +
                    ') streams=' + $best.strm + ' (' + (Format-Mult $best.smult) +
                    ') median=' + (Format-Ms $best.med) + ' ms  (' + $gain + 'x faster)')
        if ($cur.throughput_mb_s -and $best.throughput_mb_s) {
            Write-Host ('  throughput   : current ' + $cur.throughput_mb_s +
                        ' MB/s, best ' + $best.throughput_mb_s + ' MB/s')
        }
    } else {
        Write-Host ("current layout : workers=$defaultWorkers was not measured in this grid")
        Write-Host ('best layout    : workers=' + $best.wrk + ' (' + (Format-Mult $best.wmult) +
                    ') streams=' + $best.strm + ' (' + (Format-Mult $best.smult) +
                    ') median=' + (Format-Ms $best.med) + ' ms')
    }

    Write-Host 'top cells:'
    $sorted | Select-Object -First $Top |
        ForEach-Object {
            $flag = if ($cur -and $_.wrk -eq $cur.wrk -and $_.strm -eq $cur.strm) { ' <- current' } else { '' }
            '  workers=' + $_.wrk.ToString().PadRight(3) +
            ' ' + (Format-Mult $_.wmult).PadRight(6) +
            ' streams=' + $_.strm.ToString().PadRight(3) +
            ' eff=' + $_.workers_eff + '/' + $_.streams_eff +
            ' chunks=' + $_.chunks.ToString().PadRight(5) +
            ' median=' + (Format-Ms $_.med).PadLeft(9) + ' ms' +
            ' mb_s=' + (Format-Num $_.mbps '0.0').PadLeft(8) + $flag
        }

    $worst = $sorted[-1]
    Write-Host ('worst cell     : workers=' + $worst.wrk + ' streams=' + $worst.strm +
                ' median=' + (Format-Ms $worst.med) + ' ms')
}

Write-Host ''
Write-Host ('rows analyzed: ' + $rows.Count)
