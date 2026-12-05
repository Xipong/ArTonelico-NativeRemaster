param([ValidateSet('lead','depth')] [string] $Phase,
      [ValidateSet('ready-depth','hardware')] [string] $BuildTag = 'ready-depth')
$ErrorActionPreference = 'Stop'

$runtime = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot "at1-runs/$BuildTag-root.txt")).Trim()
$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
$common = @{ Runtime=$runtime; CheckoutName="at1-dec03-$BuildTag" }
switch ($Phase) {
    'lead' {
        foreach ($arm in 'a1','b1','b2','a2') {
            & $benchmark @common -Label "ready-lead-qhd-$arm" -Visible -WsiLayer -SourceLead:($arm.StartsWith('b'))
        }
    }
    'depth' {
        & $benchmark @common -Label ready-depth-census -TraceRange '1470:1470' -QmapRasterDepth -WorldDrawSplit
        $census = Join-Path $PSScriptRoot 'at1-runs/ready-depth-census/game/out/native.log'
        $selectedDraws = @(Select-String -LiteralPath $census -Pattern '\[world-object-path\].*decision=native_direct_raster_depth')
        Write-Output "Qmap raster-depth census marked $($selectedDraws.Count) objects"
        if ($selectedDraws.Count) {
            foreach ($arm in 'a1','b1','b2','a2') {
                & $benchmark @common -Label "ready-depth-qhd-$arm" -Visible -GpuTiming -QmapRasterDepth:($arm.StartsWith('b'))
            }
            & $benchmark @common -Label ready-depth-qhd-125-a -Visible -GpuTiming -RenderPercent 125
            & $benchmark @common -Label ready-depth-qhd-125-b -Visible -GpuTiming -RenderPercent 125 -QmapRasterDepth
            & $benchmark @common -Label ready-depth-qhd-img -VisualComparison -QmapRasterDepth
        }
    }
}
