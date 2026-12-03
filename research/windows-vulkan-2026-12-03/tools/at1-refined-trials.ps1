param([ValidateSet('early','cache','wave','validate')] [string] $Phase)
$ErrorActionPreference = 'Stop'

$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'at1-runs/refined-root.txt')).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$common = @{ Runtime=$runtime; CheckoutName='at1-dec03-refined' }
switch ($Phase) {
    'early' {
        & $benchmark @common -Label early-qhd-a1 -Visible -WsiLayer
        & $benchmark @common -Label early-qhd-b1 -Visible -WsiLayer -EarlyAcquire
        & $benchmark @common -Label early-qhd-b2 -Visible -WsiLayer -EarlyAcquire
        & $benchmark @common -Label early-qhd-a2 -Visible -WsiLayer
    }
    'cache' {
        & $benchmark @common -Label cache-seed -PipelineCache record -ShortBoot -TraceRange '0:0'
        $seed = Join-Path $PSScriptRoot 'at1-runs/cache-seed/game/isolated-user-data/native-vulkan-pipeline-cache.bin'
        if (!(Test-Path -LiteralPath $seed -PathType Leaf)) { throw 'PLAYER did not produce the qualified pipeline-cache seed' }
        & $benchmark @common -Label cache-a1 -PipelineCache record -ShortBoot -TraceRange '0:0'
        & $benchmark @common -Label cache-b1 -PipelineCache replay -PipelineSeed $seed -ShortBoot -TraceRange '0:0'
        & $benchmark @common -Label cache-b2 -PipelineCache replay -PipelineSeed $seed -ShortBoot -TraceRange '0:0'
        & $benchmark @common -Label cache-a2 -PipelineCache record -ShortBoot -TraceRange '0:0'
    }
    'wave' {
        & $benchmark @common -Label wave-refined-125 -WaveStress -RenderPercent 125 -HitchHistoryThreshold 30 -TraceRange '0:0'
    }
    'validate' {
        & $benchmark @common -Label refined-100-gpu -Visible -GpuTiming
        & $benchmark @common -Label refined-125-gpu -Visible -GpuTiming -WsiLayer -RenderPercent 125
        & $benchmark @common -Label refined-125-early -Visible -GpuTiming -WsiLayer -RenderPercent 125 -EarlyAcquire
        & $benchmark @common -Label refined-100-img -VisualComparison
    }
}
