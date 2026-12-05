param([Parameter(Mandatory)] [string] $Label)
$ErrorActionPreference = 'Stop'

$run = Join-Path $PSScriptRoot "at1-runs/$Label"
$timing = Join-Path $run 'game/isolated-user-data/frame-timing.txt'
$deadline = [DateTime]::UtcNow.AddMinutes(11)
function Wait-Frame([int] $target) {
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

Wait-Frame 30180
$session = 'AT1WaveGpu-' + [Guid]::NewGuid().ToString('N')
$trace = Join-Path $run 'late-dxgkrnl.etl'
& logman.exe create trace $session -p Microsoft-Windows-DxgKrnl 0xC008001 5 -o $trace -max 256 -f bincirc -ets
if ($LASTEXITCODE -ne 0) { throw 'Could not start the owned DxgKrnl session' }
try {
    Wait-Frame 30900
    & logman.exe query $session -ets | Set-Content -LiteralPath (Join-Path $run 'late-etw-session.txt')
} finally {
    & logman.exe stop $session -ets
}

$exporter = Join-Path $PSScriptRoot '../2006-1431-draw-calls-20-8/export_dxgkrnl_packets.exe'
& $exporter $trace 1> (Join-Path $run 'late-packets.csv') 2> (Join-Path $run 'late-packets.stderr')
if ($LASTEXITCODE -ne 0) { throw 'Could not export the DxgKrnl packets' }
