param([ValidateSet('short','long')] [string] $Phase)
$ErrorActionPreference = 'Stop'

$runRoot = Join-Path $PSScriptRoot 'at1-runs'
$marker = Join-Path $runRoot 'hardware-root.txt'
$limit = [DateTime]::UtcNow.AddMinutes(15)
while (!(Test-Path -LiteralPath $marker)) {
    if ([DateTime]::UtcNow -gt $limit) { throw 'The combined PLAYER build did not finish in time' }
    Start-Sleep -Seconds 2
}
$runtime = (Get-Content -Raw -LiteralPath $marker).Trim()
Copy-Item -LiteralPath (Join-Path $runtime 'build-receipt.json') -Destination (Join-Path $runRoot 'hardware-build-receipt.json')
$ready = Join-Path $PSScriptRoot 'at1-ready-depth-trials.ps1'
$wave = Join-Path $PSScriptRoot 'at1-wave-overlap-trials.ps1'

$slotLimit = [DateTime]::UtcNow.AddMinutes(6)
while (Get-Process -Name 'ArTonelico','PresentMon-2.6.0-x64','at1-etw-loss','check-etw-session-loss' -ErrorAction SilentlyContinue) {
    if ([DateTime]::UtcNow -gt $slotLimit) { throw 'Another replay still owns the Windows test slot' }
    Start-Sleep -Seconds 2
}

function Record-SystemLoad([string] $step) {
    $build = @(Get-Process -Name 'clang++','ninja','cmake','rustc' -ErrorAction SilentlyContinue |
        Select-Object ProcessName,Id,CPU)
    [pscustomobject]@{ utc=[DateTime]::UtcNow.ToString('O'); phase=$step; build_processes=$build } |
        ConvertTo-Json -Compress -Depth 4 | Add-Content -LiteralPath (Join-Path $runRoot 'hardware-background.jsonl')
}

switch ($Phase) {
    'short' {
        Record-SystemLoad 'readiness start'
        & $ready -Phase lead -BuildTag hardware
        Record-SystemLoad 'title timing start'
        & $wave -Phase title-timing -BuildTag hardware
        Record-SystemLoad 'raster depth start'
        & $ready -Phase depth -BuildTag hardware
        Record-SystemLoad 'short end'
    }
    'long' {
        Record-SystemLoad 'trail visual check start'
        $benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
        $trail = Join-Path $PSScriptRoot 'at1-viola-trail-inputs.txt'
        & $benchmark -Label viola-trail-audit -Runtime $runtime -CheckoutName at1-dec03-hardware `
            -ViolaInputTape $trail -VisualComparison -SnapshotFrames @(1419,1437,1456,1474,1493,1514,1533,1558)
        $confirmed = Join-Path $runRoot 'viola-trail-confirmed'
        $auditLimit = [DateTime]::UtcNow.AddMinutes(5)
        while (!(Test-Path -LiteralPath $confirmed)) {
            if ([DateTime]::UtcNow -gt $auditLimit) { break }
            Start-Sleep -Seconds 2
        }
        Record-SystemLoad 'wave handoff start'
        & $wave -Phase wave-handoff -BuildTag hardware
        Record-SystemLoad 'wave overlap start'
        $etw = Start-Job -ScriptBlock { param($capture) & $capture -Label wave-overlap-125 } `
            -ArgumentList (Join-Path $PSScriptRoot 'at1-wave-kernel-gpu.ps1')
        try {
            & $wave -Phase wave-overlap -BuildTag hardware
        } finally {
            Receive-Job -Job $etw -Wait -AutoRemoveJob
        }
        Record-SystemLoad 'long end'
    }
}
