param([ValidateSet('normal','stable')] [string[]] $Modes = @('normal'),
      [ValidatePattern('^[a-z0-9-]*$')] [string] $Suffix = '',
      [switch] $Refined,
      [switch] $Hardware,
      [ValidateRange(640,2560)] [int] $Width = 2560,
      [ValidateRange(360,1440)] [int] $Height = 1440,
      [ValidateSet(100,125)] [int] $RenderPercent = 125)
$ErrorActionPreference = 'Stop'

$sdk = '\\wsl.localhost\Ubuntu-24.04\home\lab\agent-work-main\toolchains\performance-lab\amd'
$output = Join-Path $PSScriptRoot ("at1-runs/rdp-clocks-" + ($Modes -join '-') + $Suffix)
$null = New-Item -ItemType Directory -Path $output
if (Get-Process -Name 'RadeonDeveloperService*','RadeonDeveloperPanel*','ArTonelico' -ErrorAction SilentlyContinue) {
    throw 'Another process owns the Radeon test slot'
}
if ($Hardware -and $Refined) { throw 'Choose one PLAYER build' }
$runtimeTag = if ($Hardware) { 'hardware' } elseif ($Refined) { 'refined' } else { 'runtime-trials' }
$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot "at1-runs/$runtimeTag-root.txt")).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$connection = @('--remote-host','127.0.0.1','--remote-port','27300','--process','ArTonelico.exe','--mode','clocks','--verbose')
$rdp = Join-Path $sdk 'RadeonDeveloperPanelCLI.exe'
function Restore-NormalClock {
    param([string] $Label)
    $reset = Start-Process -PassThru -WindowStyle Hidden -FilePath $rdp -WorkingDirectory $sdk `
        -ArgumentList ($connection + @('--clock-mode','normal')) `
        -RedirectStandardOutput (Join-Path $output "$Label.stdout") -RedirectStandardError (Join-Path $output "$Label.stderr")
    try { return $reset.WaitForExit(8000) -and $reset.ExitCode -eq 0 -and
                  ((Get-Content -Raw -LiteralPath (Join-Path $output "$Label.stdout")) -match 'Clock mode set to: Normal') }
    finally { if (!$reset.HasExited) { $reset.Kill(); $reset.WaitForExit() } }
}
$service = Start-Process -PassThru -WindowStyle Hidden -FilePath (Join-Path $sdk 'RadeonDeveloperServiceCLI.exe') `
    -WorkingDirectory $sdk -RedirectStandardOutput (Join-Path $output 'service.stdout') `
    -RedirectStandardError (Join-Path $output 'service.stderr')
try {
    Start-Sleep -Seconds 2
    if ($service.HasExited) { throw 'Radeon Developer Service exited before the test' }
    $number = 0
    foreach ($mode in $Modes) {
        $number++
        $sample = if (@($Modes | Where-Object { $_ -eq $mode }).Count -gt 1) { "$mode-$number" } else { $mode }
        $apply = Start-Process -PassThru -WindowStyle Hidden -FilePath $rdp -WorkingDirectory $sdk `
            -ArgumentList ($connection + @('--clock-mode',$mode)) `
            -RedirectStandardOutput (Join-Path $output "$sample.stdout") -RedirectStandardError (Join-Path $output "$sample.stderr")
        $label = "rdp-clock-$sample$Suffix"
        $job = Start-Job -ArgumentList $benchmark,$runtime,$label,$runtimeTag,$Width,$Height,$RenderPercent -ScriptBlock {
            param($benchmark,$runtime,$label,$runtimeTag,$width,$height,$renderPercent)
            $variant = switch ($runtimeTag) {
                'hardware' { @{CheckoutName='at1-dec03-hardware'; DisableTitleTiming=$true} }
                'refined' { @{CheckoutName='at1-dec03-refined'} }
                default { @{NoWsiRange='1390:1540'; ObstacleScene=$true} }
            }
            & $benchmark @variant -Label $label -Runtime $runtime -RenderPercent $renderPercent -ReplayFrames 2200 `
                -Width $width -Height $height -GpuTiming -WsiLayer
        }
        $restored = $mode -eq 'normal'
        try {
            $deadline = [DateTime]::UtcNow.AddSeconds(70)
            $frameTiming = Join-Path $PSScriptRoot "at1-runs/$label/game/isolated-user-data/frame-timing.txt"
            $frame = 0
            while ($frame -lt 1570) {
                if ($job.State -ne 'Running' -or [DateTime]::UtcNow -gt $deadline) { throw 'Radeon replay did not reach the scoring window' }
                if (Test-Path -LiteralPath $frameTiming) {
                    $last = Get-Content -LiteralPath $frameTiming -Tail 1
                    if ($last -match '^(\d+) ') { $frame = [int]$Matches[1] }
                }
                if ($frame -lt 1570) { Start-Sleep -Milliseconds 250 }
            }
            if ($mode -eq 'stable') {
                $restored = Restore-NormalClock 'restore'
            }
            if (!$restored) { throw 'Radeon normal clock restore did not acknowledge' }
            if (!$apply.WaitForExit(2000) -or $apply.ExitCode -ne 0) { throw "Radeon mode $mode did not acknowledge" }
            Receive-Job $job -Wait
        } finally {
            if (!$apply.HasExited) { $apply.Kill(); $apply.WaitForExit() }
            if (!$restored) { $restored = Restore-NormalClock 'restore-retry' }
            if ($job.State -eq 'Running') {
                $status = Join-Path $PSScriptRoot "at1-runs/$label/launch-status.json"
                if (Test-Path -LiteralPath $status) { $null = New-Item -ItemType File -Path ($status+'.cancel') -Force }
                $null = Wait-Job -Job $job -Timeout 8
            }
            if ($job.State -ne 'Running') { Remove-Job -Job $job }
        }
    }
} finally {
    if (!$service.HasExited) { $service.Kill(); $service.WaitForExit() }
}
