param([ValidateSet('title-timing','wave-handoff','wave-overlap')] [string] $Phase,
      [ValidateSet('wave-overlap','hardware')] [string] $BuildTag = 'wave-overlap')
$ErrorActionPreference = 'Stop'

$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot "at1-runs/$BuildTag-root.txt")).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$common = @{ Runtime=$runtime; CheckoutName="at1-dec03-$BuildTag" }
switch ($Phase) {
    'title-timing' {
        foreach ($arm in 'a1','b1','b2','a2') {
            & $benchmark @common -Label "title-timing-qhd-$arm" -Visible -WsiLayer -DisableTitleTiming:($arm.StartsWith('b'))
        }
        & $benchmark @common -Label title-timing-125-a -Visible -WsiLayer -GpuTiming -RenderPercent 125
        & $benchmark @common -Label title-timing-125-b -Visible -WsiLayer -GpuTiming -RenderPercent 125 -DisableTitleTiming
    }
    'wave-handoff' {
        & $benchmark @common -Label wave-handoff-125 -WaveStress -RenderPercent 125 -HitchHistoryThreshold 30 `
            -TraceRange '0:0' -ProtectHandoff
    }
    'wave-overlap' {
        & $benchmark @common -Label wave-overlap-125 -WaveStress -RenderPercent 125 -HitchHistoryThreshold 25 `
            -TraceRange '30590:30615' -ProtectHandoff -DisableTitleTiming -EncodeBeforeFence
    }
}
