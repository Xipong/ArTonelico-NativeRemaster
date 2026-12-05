param([Parameter(Mandatory)] [string] $Tape,[switch] $Supplemental)
$ErrorActionPreference = 'Stop'

$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'at1-runs/hardware-root.txt')).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$common = @{ Runtime=$runtime; CheckoutName='at1-dec03-hardware'; ViolaInputTape=$Tape; Visible=$true; GpuTiming=$true; WsiLayer=$true }
& $benchmark @common -Label viola-trail-100-a
& $benchmark @common -Label viola-trail-100-b -DisableTitleTiming
if ($Supplemental) {
    & $benchmark @common -Label viola-trail-125-b -DisableTitleTiming -RenderPercent 125
}
