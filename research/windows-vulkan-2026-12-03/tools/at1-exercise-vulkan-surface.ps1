param([Parameter(Mandatory)] [string] $Runtime,
      [Parameter(Mandatory)] [string] $CheckoutName,
      [Parameter(Mandatory)] [string] $Label,
      [switch] $SourceLead)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class At1TestWindow {
    [StructLayout(LayoutKind.Sequential)]
    public struct Rect { public int Left, Top, Right, Bottom; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32.dll")] public static extern bool MoveWindow(IntPtr window, int x, int y, int width, int height, bool repaint);
    [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr window, int command);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr window);
}
'@

$run = Join-Path $PSScriptRoot "at1-runs/$Label"
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$deadline = [DateTime]::UtcNow.AddSeconds(70)
$benchmarkJob = Start-Job -ArgumentList $benchmark,$Runtime,$CheckoutName,$Label,$SourceLead.IsPresent -ScriptBlock {
    param($benchmark,$runtime,$checkout,$label,$sourceLead)
    & $benchmark -Label $label -Runtime $runtime -CheckoutName $checkout -Visible -SourceLead:$sourceLead `
        -ReplayFrames 2200 -HitchHistoryThreshold 35
}

function Wait-Until([scriptblock] $ready) {
    while ($benchmarkJob.State -eq 'Running' -and [DateTime]::UtcNow -lt $deadline) {
        if (& $ready) { return }
        Start-Sleep -Milliseconds 100
    }
    throw 'The target window or game frame was not observed'
}

$window = [IntPtr]::Zero
$saved = New-Object At1TestWindow+Rect
try {
    $launch = Join-Path $run 'launch-status.json'
    Wait-Until { Test-Path -LiteralPath $launch }
    $status = Get-Content -Raw -LiteralPath $launch | ConvertFrom-Json
    if ($status.desktop -ne 'Default') { throw 'Expected the isolated visible PLAYER' }
    $player = Get-Process -Id $status.pid
    Wait-Until { $player.Refresh(); $player.MainWindowHandle -ne [IntPtr]::Zero }
    $window = $player.MainWindowHandle
    if (![At1TestWindow]::GetWindowRect($window,[ref]$saved)) { throw 'Could not read the target window rectangle' }
    $timings = Join-Path $run 'game/isolated-user-data/frame-timing.txt'
    Wait-Until {
        if (!(Test-Path -LiteralPath $timings)) { return $false }
        $last = Get-Content -LiteralPath $timings -Tail 1
        return ($last -match '^(\d+) ' -and [int]$Matches[1] -ge 1200)
    }
    if (![At1TestWindow]::MoveWindow($window,$saved.Left,$saved.Top,1600,930,$true)) { throw 'Resize failed' }
    Start-Sleep -Milliseconds 550
    if (![At1TestWindow]::ShowWindowAsync($window,6)) { throw 'Minimize request failed' }
    Wait-Until { [At1TestWindow]::IsIconic($window) }
    Start-Sleep -Milliseconds 550
    if (![At1TestWindow]::ShowWindowAsync($window,9)) { throw 'Restore request failed' }
    Wait-Until { ![At1TestWindow]::IsIconic($window) }
    if (![At1TestWindow]::MoveWindow($window,$saved.Left,$saved.Top,($saved.Right-$saved.Left),($saved.Bottom-$saved.Top),$true)) {
        throw 'Restoring the original window rectangle failed'
    }
    Receive-Job -Job $benchmarkJob -Wait
} finally {
    if ($benchmarkJob.State -ne 'Running') { Remove-Job -Job $benchmarkJob }
}
