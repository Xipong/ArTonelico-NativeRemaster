param([Parameter(Mandatory)] [string] $Label)
$ErrorActionPreference = 'Stop'

$run = Join-Path $PSScriptRoot "at1-runs/$Label"
$timing = Join-Path $run 'game/isolated-user-data/frame-timing.txt'
$deadline = [DateTime]::UtcNow.AddMinutes(11)

function Wait-PlayerFrame([int] $target) {
    while ([DateTime]::UtcNow -lt $deadline) {
        if (Test-Path -LiteralPath $timing) {
            try {
                $row = Get-Content -LiteralPath $timing -Tail 1
                if ($row -match '^([0-9]+)\s+' -and [int]$Matches[1] -ge $target) { return }
            } catch [System.IO.IOException] {}
        }
        Start-Sleep -Milliseconds 750
    }
    throw "The PLAYER did not reach frame $target"
}

function Trace-Frames([int] $first, [int] $last, [string] $purpose) {
    Wait-PlayerFrame $first
    $current = & wpr.exe -status | Out-String
    if ($LASTEXITCODE -ne 0 -or $current -notmatch 'WPR is not recording') {
        throw 'A WPR recording is already active or the recording state could not be verified'
    }
    $session = 'AT1Wave-' + [Guid]::NewGuid().ToString('N')
    & wpr.exe -start GPU.Light -instancename $session
    if ($LASTEXITCODE -ne 0) { throw 'Windows rejected the WPR capture' }
    $finished = $false
    try {
        Wait-PlayerFrame $last
        & wpr.exe -stop (Join-Path $run "$purpose.etl") 'PLAYER hitch owner correlation' -skipPdbGen -instancename $session
        if ($LASTEXITCODE -ne 0) { throw 'WPR could not write the trace' }
        $finished = $true
    } finally {
        if (!$finished) { & wpr.exe -cancel -instancename $session }
    }
}

Trace-Frames 27150 27500 'wave'
Trace-Frames 30470 30860 'late-scene'
