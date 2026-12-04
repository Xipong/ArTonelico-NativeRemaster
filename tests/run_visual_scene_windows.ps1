# Standalone native Vulkan component. No SDL, player, game assets or swap chain.
[CmdletBinding()]
param(
    [Parameter(Mandatory=$true)][string]$VulkanRoot,
    [string]$Compiler = 'clang++.exe'
)
$ErrorActionPreference = 'Stop'
$tests = $PSScriptRoot
$engine = Join-Path $tests '../upstream/runtime/engine'
$sdk = (Resolve-Path -LiteralPath $VulkanRoot).ProviderPath
$compilerExe = (Get-Command $Compiler -CommandType Application).Source
$work = Join-Path ([IO.Path]::GetTempPath()) ('at1-visual-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $work | Out-Null
try {
    $binary = Join-Path $work 'visual.exe'
    $sources = @('visual_scene', 'vulkan_scene', 'material_pipeline', 'texture_resource_manager',
        'vulkan_effect', 'scene_renderer', 'effect_wave', 'hse_geometry') |
        ForEach-Object { Join-Path $engine ($_.ToString() + '.cpp') }
    $flags = @('-std=c++20', '-O2', '-ffp-contract=off', '-static', "-I$engine/include", "-I$sdk/include")
    & $compilerExe @flags (Join-Path $tests 'rendering/presentation/visual_scene_vulkan.cpp') @sources (Join-Path $sdk 'lib/libat1_vulkan_hal.dll.a') '-o' $binary
    if ($LASTEXITCODE -ne 0) { throw "visual scene fixture compile/link: $LASTEXITCODE" }
    Copy-Item -LiteralPath (Join-Path $sdk 'lib/at1_vulkan_hal.dll') -Destination $work
    & $binary
    if ($LASTEXITCODE -ne 0) { throw "visual scene fixture: $LASTEXITCODE" }
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
