param([ValidateSet('wsi','gpu','wave')] [string] $Phase)
$ErrorActionPreference = 'Stop'

$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'at1-runs/runtime-trials-root.txt')).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
switch ($Phase) {
    'wsi' {
        & $benchmark -Label wsi-qhd-a1 -Runtime $runtime -Visible -WsiLayer
        & $benchmark -Label wsi-qhd-b1 -Runtime $runtime -Visible -WsiLayer -DeferAcquireFence
    }
    'gpu' {
        & $benchmark -Label scene-qhd-a1 -Runtime $runtime -GpuTiming -WsiLayer -RenderPercent 125 -TraceRange '1390:1540'
        & $benchmark -Label scene-qhd-b1 -Runtime $runtime -GpuTiming -WsiLayer -RenderPercent 125 -NoWsiRange '1390:1540'
        & $benchmark -Label cull-qhd-a1 -Runtime $runtime -GpuTiming
        & $benchmark -Label cull-qhd-b1 -Runtime $runtime -GpuTiming -CullMixedCoverage
    }
    'wave' {
        & $benchmark -Label wave-qhd-b1 -Runtime $runtime -WaveStress -RenderPercent 125 -HitchHistoryThreshold 100 -TraceRange '0:0'
    }
}
