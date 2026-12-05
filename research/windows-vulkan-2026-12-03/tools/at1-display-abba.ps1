param([ValidateSet(100,125)] [int] $RenderPercent = 100,
      [ValidatePattern('^[a-z0-9-]+$')] [string] $RunLabel = 'clock')
$ErrorActionPreference = 'Stop'

$baseline = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'at1-runs/baseline-root.txt')).Trim()
$candidate = (Get-Content -Raw -LiteralPath (Join-Path $PSScriptRoot 'at1-runs/clock-root.txt')).Trim()
foreach ($build in @(
    @{ Path=$baseline; Revision='268c1354aa4dfd7b1efa086c5ccc49091cf4a83e' },
    @{ Path=$candidate; Revision='2eb7624ee33a48756268e2ed36ac06a437aafff5' }
)) {
    $receipt = Get-Content -Raw -LiteralPath (Join-Path $build.Path 'build-receipt.json') | ConvertFrom-Json
    if ($receipt.status -ne 'built' -or $receipt.runtime_revision -ne $build.Revision) {
        throw "Unexpected build provenance for $($build.Path)"
    }
}

$benchmark = Join-Path $PSScriptRoot 'at1-run-viola.ps1'
foreach ($arm in @(
    @{ Name='a1'; Runtime=$baseline }, @{ Name='b1'; Runtime=$candidate },
    @{ Name='b2'; Runtime=$candidate }, @{ Name='a2'; Runtime=$baseline }
)) {
    & $benchmark -Label "qhd-$RenderPercent-$RunLabel-$($arm.Name)" -Runtime $arm.Runtime -Visible -RenderPercent $RenderPercent
}
