param(
    [Parameter(Mandatory)] [ValidatePattern('^[a-z0-9-]+$')] [string] $Label,
    [Parameter(Mandatory)] [string] $Runtime,
    [ValidatePattern('^[a-z0-9-]+$')] [string] $CheckoutName = 'at1-dec03-source-pacing',
    [ValidatePattern('^\d+:\d+$')] [string] $TraceRange = '1390:1550',
    [ValidateRange(640,2560)] [int] $Width = 2560,
    [ValidateRange(360,1440)] [int] $Height = 1440,
    [ValidateSet(100,125)] [int] $RenderPercent = 100,
    [ValidateRange(1580,2200)] [int] $ReplayFrames = 1580,
    [ValidatePattern('^\d+:\d+$')] [string] $NoWsiRange,
    [ValidateRange(20,1000)] [int] $HitchHistoryThreshold,
    [ValidateSet('record','replay','persist')] [string] $PipelineCache,
    [ValidateSet('usage','small')] [string] $VulkanMemoryHint,
    [string] $PipelineSeed,
    [string] $ViolaInputTape,
    [ValidateRange(1351,1550)] [int] $InputMapFrame,
    [switch] $InputAllPolls,
    [switch] $NoViolaWalk,
    [switch] $ObstacleScene,
    [int[]] $SnapshotFrames = @(1350,1480,1530),
    [switch] $Visible,
    [switch] $Fullscreen,
    [switch] $GpuTiming,
    [switch] $GpuProfile,
    [switch] $DeferAcquireFence,
    [switch] $EarlyAcquire,
    [switch] $SourceLead,
    [switch] $QmapRasterDepth,
    [switch] $HipSnapshotBounds,
    [switch] $MapInterlock,
    [switch] $WorldDrawSplit,
    [switch] $ProtectHandoff,
    [switch] $EncodeBeforeFence,
    [switch] $DisableTitleTiming,
    [switch] $DeferFrameLog,
    [switch] $WsiLayer,
    [switch] $VulkanResourceLayer,
    [switch] $VulkanBufferedResourceLayer,
    [switch] $CullMixedCoverage,
    [switch] $VisualComparison,
    [switch] $ShortBoot,
    [switch] $OpeningProbe,
    [string] $TransitionCard,
    [string] $BattleCard,
    [ValidateRange(1580,35300)] [int] $CampaignFrames,
    [switch] $WaveStress
)

$ErrorActionPreference = 'Stop'
$slotDeadline = [DateTime]::UtcNow.AddMinutes(6)
while (Get-Process -Name 'ArTonelico' -ErrorAction SilentlyContinue) {
    if ([DateTime]::UtcNow -gt $slotDeadline) { throw 'Another run still owns the Windows test slot' }
    Start-Sleep -Seconds 2
}
$shared = '\\wsl.localhost\Ubuntu-24.04\home\lab\agent-work-main'
$checkout = Join-Path $shared "tmp/$CheckoutName"
$installed = Join-Path $shared 'builds/ArTonelicoNative/PLAYER'
$probe = Join-Path $PSScriptRoot '../new-chat/work/probe-at1-on-windows.py'
$card = Join-Path $shared 'logs/agent-runs/at-v14-save-slot01-9caa9bd3d3e14bf898dbcbf184e2ed22/kept/out/card-evidence.zip'
$run = Join-Path $PSScriptRoot "at1-runs/$Label"
$null = New-Item -ItemType Directory -Path $run
$program = (Get-Item -LiteralPath (Join-Path $Runtime 'ArTonelico.exe')).FullName
$runtimeDigest = (Get-FileHash -LiteralPath $program -Algorithm SHA256).Hash
$runtimeDigest | Set-Content -LiteralPath (Join-Path $run 'player.sha256')
$statusFile = Join-Path $run 'launch-status.json'
$launcher = Join-Path $checkout 'tools/windows_private_launch.ps1'
if ($NoWsiRange) { $TraceRange = $NoWsiRange }
if ($WaveStress -and ($Visible -or $VisualComparison -or $NoWsiRange)) { throw 'Wave stress uses the isolated timing route' }
if ($InputMapFrame -and (!$Visible -or !$NoViolaWalk)) { throw 'Input tracing needs a visible Viola replay without a movement tape' }
if ($InputAllPolls -and !$InputMapFrame) { throw 'Input poll tracing needs the synthetic input marker' }
if ($BattleCard -and !$CampaignFrames) { throw 'The battle replay needs an explicit ending frame' }
if (@($WsiLayer, $VulkanResourceLayer, $VulkanBufferedResourceLayer).Where({ $_ }).Count -gt 1) {
    throw 'Select one Vulkan timing layer'
}
if ($Visible -or $PipelineSeed) { $launcherSource = Get-Content -Raw -LiteralPath $launcher }
if ($Visible) {
    $launcherSource = $launcherSource.Replace('string name="ArTonelico_"+Guid.NewGuid().ToString("N");', 'string name="Default";')
    $launcherSource = $launcherSource.Replace('desktop=CreateDesktop(name,IntPtr.Zero,IntPtr.Zero,0,0x01ff,IntPtr.Zero);', '')
    $launcherSource = $launcherSource.Replace('Require(desktop!=IntPtr.Zero,"CreateDesktopW");', '')
    if (!$launcherSource.Contains('string name="Default";') -or $launcherSource.Contains('desktop=CreateDesktop(')) { throw 'Visible launcher substitution did not match' }
}
if ($PipelineSeed) {
    if ($PipelineCache -ne 'replay') { throw 'A cache seed requires read-only replay mode' }
    $PipelineSeed = (Get-Item -LiteralPath $PipelineSeed).FullName
    $configLine = '$cfg = Get-Content -LiteralPath $Config -Raw -Encoding UTF8 | ConvertFrom-Json'
    if (!$launcherSource.Contains($configLine)) { throw 'Cache seeding insertion did not match' }
    $launcherSource = $launcherSource.Replace($configLine, $configLine + "`n" + @'
$seedTarget = Join-Path $cfg.cwd 'native-vulkan-pipeline-cache.bin'
if (Test-Path -LiteralPath $seedTarget) { throw 'The isolated pipeline cache already exists' }
Copy-Item -LiteralPath $env:AT1_PIPELINE_CACHE_SEED_QA -Destination $seedTarget
'@)
}
if ($Visible -or $PipelineSeed) {
    $launcher = Join-Path $run 'windows-trial.ps1'
    $launcherSource | Set-Content -LiteralPath $launcher -Encoding utf8
}

$timing = if ($GpuTiming) { 'gpu' } else { 'cpu' }
$fullscreenValue = if ($Fullscreen) { '1' } else { '0' }
$argsForProbe = @('--root', $Runtime, '--game-data', (Join-Path $installed 'game-data'), '--route',
    '--width', "$Width", '--height', "$Height", '--render-percent', "$RenderPercent", '--widescreen', '1',
    '--fullscreen', $fullscreenValue, '--frame-latency', '0', '--present-mode', 'fifo',
    '--gpu-backend', 'vulkan', '--fps-limit', '60', '--interpolation-hz', '0')
if ($BattleCard) {
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Russian-NoHD.at1pack'), '--qa-card-evidence', $BattleCard,
        '--skip-opening', '0', '--frames', "$CampaignFrames", '--timeout', '260')
    foreach ($tap in Get-Content -LiteralPath (Join-Path $PSScriptRoot 'at1-viola-battle-inputs.txt')) {
        if ([int]($tap.Split(':')[0]) -lt $CampaignFrames) { $argsForProbe += @('--press', $tap) }
    }
} elseif ($WaveStress -or $CampaignFrames) {
    $frameLimit = if ($WaveStress) { 31000 } else { $CampaignFrames }
    $replayTimeout = if ($WaveStress) { 1040 } else { [int]([Math]::Ceiling($frameLimit/60) + 115) }
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Russian-NoHD.at1pack'), '--frames', "$frameLimit", '--timeout', "$replayTimeout")
    foreach ($tap in Get-Content -LiteralPath (Join-Path $checkout 'tests/fixtures/opening-wave-inputs.txt')) {
        $frame = [int]($tap.Split(':')[0])
        if ($frame -lt $frameLimit) { $argsForProbe += @('--press', $tap) }
    }
} elseif ($OpeningProbe) {
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Russian-NoHD.at1pack'), '--frames', '240', '--timeout', '180')
} elseif ($ShortBoot) {
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Japanese.at1pack'), '--skip-opening', '1',
        '--frames', '240', '--timeout', '75')
} elseif ($TransitionCard) {
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Russian.at1pack'), '--qa-card-evidence', $TransitionCard,
        '--skip-opening', '1', '--frames', '2810', '--timeout', '120',
        '--press', '650:start:35', '--press', '1060:circle:20', '--press', '1500:circle:20',
        '--press', '1990:circle:20', '--press', '2350:lright:420', '--press', '2780:circle:8')
} else {
    $argsForProbe += @('--resource-pack', (Join-Path $installed 'Japanese.at1pack'), '--qa-card-evidence', $card,
        '--skip-opening', '1', '--frames', "$ReplayFrames", '--timeout', '85',
        '--press', '375:start:8', '--press', '470:circle:8', '--press', '550:circle:8',
        '--press', '855:circle:8', '--press', '950:circle:8')
    if (@($ObstacleScene, [bool]$ViolaInputTape, $NoViolaWalk).Where({ $_ }).Count -gt 1) { throw 'Choose one Viola input configuration' }
    $walk = if ($NoViolaWalk) {
        @()
    } elseif ($ObstacleScene) {
        '1420:down+right:114'
    } elseif ($ViolaInputTape) {
        Get-Content -LiteralPath $ViolaInputTape
    } else {
        Get-Content -LiteralPath (Join-Path $PSScriptRoot 'at1-viola-trail-inputs.txt')
    }
    foreach ($tap in $walk) {
        if ($tap -notmatch '^\d+:[a-z+]+:\d+$') { throw "Invalid Viola input tape entry $tap" }
        $argsForProbe += @('--press', $tap)
    }
}
if ($VisualComparison) {
    foreach ($frame in $SnapshotFrames) { $argsForProbe += @('--present-frame', "$frame") }
} else {
    $argsForProbe += @('--frame-timing', '--real-audio', '--pipeline-timing', $timing)
}

$job = $null
$presentMon = $null
$loss = $null
$presentSession = $null
try {
    $recipe = @{
        probe=$probe; checkout=$checkout; run=$run; launcher=$launcher;
        status=$statusFile; trace=$TraceRange; args=$argsForProbe;
        noWsi=$NoWsiRange; hitchMs=$HitchHistoryThreshold; deferFence=[bool]$DeferAcquireFence
        earlyAcquire=[bool]$EarlyAcquire; cacheMode=$PipelineCache; cacheSeed=$PipelineSeed
        sourceLead=[bool]$SourceLead; qmapRasterDepth=[bool]$QmapRasterDepth; worldDrawSplit=[bool]$WorldDrawSplit
        hipSnapshotBounds=[bool]$HipSnapshotBounds
        mapInterlock=[bool]$MapInterlock
        inputMapFrame=$InputMapFrame
        inputAllPolls=[bool]$InputAllPolls
        protectHandoff=[bool]$ProtectHandoff; encodeBeforeFence=[bool]$EncodeBeforeFence
        disableTitleTiming=[bool]$DisableTitleTiming
        deferFrameLog=[bool]$DeferFrameLog
        memoryHint=$VulkanMemoryHint
        gpuProfile=[bool]$GpuProfile
        cullMixed=[bool]$CullMixedCoverage
        vulkanLayer=if ($VulkanResourceLayer -or $VulkanBufferedResourceLayer) { 'VK_LAYER_AT1_ResourceTiming' } `
            elseif ($WsiLayer) { 'VK_LAYER_AT1_WsiTiming' }
        vulkanLayerPath=if ($VulkanBufferedResourceLayer) { Join-Path $PSScriptRoot 'at1-resource-buffered-layer' } `
            elseif ($VulkanResourceLayer) { Join-Path $PSScriptRoot 'at1-resource-layer' } `
            elseif ($WsiLayer) { Join-Path $PSScriptRoot '../2006-1431-draw-calls-20-8/viola-wsi-layer' }
    }
    $job = Start-Job -ArgumentList $recipe -ScriptBlock {
        param($recipe)
        $env:AT1_RESEARCH_LAUNCHER = $recipe.launcher
        $env:AT1_RESEARCH_LIVE_STATUS = $recipe.status
        $env:AT1_RENDER_TAIL_TRACE = if ($recipe.trace -eq '0:0') { $null } else { $recipe.trace }
        $env:AT1_GPU_SUBMISSION_DEPTH_QA = '2'
        $env:AT1_VULKAN_DEFER_ACQUIRE_FENCE_QA = if ($recipe.deferFence) { '1' } else { $null }
        $env:AT1_VULKAN_EARLY_ACQUIRE_QA = if ($recipe.earlyAcquire) { '1' } else { $null }
        $env:AT1_VULKAN_SOURCE_LEAD_QA = if ($recipe.sourceLead) { '1' } else { $null }
        $env:AT1_QMAP_RASTER_DEPTH_QA = if ($recipe.qmapRasterDepth) { '1' } else { $null }
        $env:AT1_HIP_SNAPSHOT_BOUNDS_QA = if ($recipe.hipSnapshotBounds) { '1' } else { $null }
        $env:AT1_VULKAN_MAP_INTERLOCK_QA = if ($recipe.mapInterlock) { '1' } else { $null }
        $env:AT1_INPUT_EDGE_TRACE_QA = if ($recipe.inputAllPolls) { '2' } elseif ($recipe.inputMapFrame) { '1' } else { $null }
        $env:AT1_INPUT_MAP_KEY_FRAME_QA = if ($recipe.inputMapFrame) { [string]$recipe.inputMapFrame } else { $null }
        $env:AT1_WORLD_DRAW_SPLIT_TRACE = if ($recipe.worldDrawSplit) { '1' } else { $null }
        $env:AT1_VULKAN_SOURCE_HANDOFF_QA = if ($recipe.protectHandoff) { '1' } else { $null }
        $env:AT1_VULKAN_SOURCE_ENCODE_BEFORE_FENCE_QA = if ($recipe.encodeBeforeFence) { '1' } else { $null }
        $env:AT1_VULKAN_DISABLE_TITLE_TIMING_QA = if ($recipe.disableTitleTiming) { '1' } else { $null }
        $env:AT1_FRAME_LOG_DEFER_FLUSH_QA = if ($recipe.deferFrameLog) { '1' } else { $null }
        $env:AT1_VULKAN_MEMORY_HINT_QA = $recipe.memoryHint
        $env:AT1_HAL_PIPELINE_CACHE = if ($recipe.cacheMode) { $recipe.cacheMode } else { $null }
        $env:AT1_PIPELINE_CACHE_SEED_QA = if ($recipe.cacheSeed) { $recipe.cacheSeed } else { $null }
        $env:AT1_HAL_GPU_PROFILE = if ($recipe.gpuProfile) { '1' } else { $null }
        $env:AT1_HITCH_HISTORY_MS = if ($recipe.hitchMs) { [string]$recipe.hitchMs } else { $null }
        $env:AT1_SCENE_ONLY_QA = if ($recipe.noWsi) { '1' } else { $null }
        $env:AT1_WORLD_SCISSOR_CULL_QA = if ($recipe.cullMixed) { '1' } else { $null }
        if ($recipe.vulkanLayer) {
            $env:VK_LAYER_PATH = $recipe.vulkanLayerPath
            $env:VK_INSTANCE_LAYERS = $recipe.vulkanLayer
            $env:AT1_WSI_TIMING_LOG = Join-Path $recipe.run 'wsi.csv'
        }
        $arguments = $recipe.args
        & python -B $recipe.probe $recipe.checkout (Join-Path $recipe.run 'game') @arguments *> (Join-Path $recipe.run 'game.stdout')
        $LASTEXITCODE
    }
    if ($Visible) {
        $deadline = [DateTime]::UtcNow.AddSeconds(75)
        while (!(Test-Path -LiteralPath $statusFile)) {
            if ($job.State -ne 'Running' -or [DateTime]::UtcNow -gt $deadline) { throw 'The visible PLAYER did not report its PID' }
            Start-Sleep -Milliseconds 125
        }
        $status = Get-Content -Raw -LiteralPath $statusFile | ConvertFrom-Json
        $actual = Get-CimInstance Win32_Process -Filter ('ProcessId = ' + [uint32]$status.pid)
        if ($status.desktop -ne 'Default' -or $actual.ExecutablePath -ne $program) { throw "Unexpected display process $($actual.ExecutablePath)" }
        $sdk = Join-Path $PSScriptRoot '../../2026-11-30/goal-pr-103-wgpu-hal-29/build/gameplay-goal/presentmon-etw'
        $presentmonExe = Join-Path $sdk 'PresentMon-2.6.0-x64.exe'
        if ((Get-FileHash -LiteralPath $presentmonExe -Algorithm SHA256).Hash -ne 'B2A706BC6AD475749E3B7E3409263AA1E6906D45BDCF993F6DBC0F660188F1AF') {
            throw 'Unexpected PresentMon build'
        }
        $presentSession = 'AT1Perf-' + [Guid]::NewGuid().ToString('N')
        $captureSeconds = if ($TransitionCard) { 90 } elseif ($CampaignFrames) { [int]([Math]::Ceiling($CampaignFrames/60) + 30) } else { 45 }
        $presentMon = Start-Process -PassThru -WindowStyle Hidden -FilePath $presentmonExe -ArgumentList @(
            '--process_id', [string]$status.pid, '--session_name', $presentSession, '--timed', "$captureSeconds",
            '--terminate_after_timed', '--terminate_on_proc_exit', '--no_console_stats', '--v1_metrics',
            '--set_circular_buffer_size', '16384', '--qpc_time', '--output_file', ('"'+(Join-Path $run 'display.csv')+'"')
        ) -RedirectStandardOutput (Join-Path $run 'presentmon.stdout') -RedirectStandardError (Join-Path $run 'presentmon.stderr')
        $loss = Start-Process -PassThru -WindowStyle Hidden -FilePath (Join-Path $PSScriptRoot 'at1-etw-loss.exe') -ArgumentList @($presentSession, ($captureSeconds + 2)) `
            -RedirectStandardOutput (Join-Path $run 'etw-session.csv') -RedirectStandardError (Join-Path $run 'etw-session.stderr')
    }
    $result = Receive-Job $job -Wait
    if ($result -ne 0) { throw "PLAYER probe failed (exit $result). See $run/game.stdout" }
    if ($VulkanBufferedResourceLayer) {
        & python -X utf8 -B (Join-Path $PSScriptRoot 'at1-export-vulkan-receipts.py') `
            (Join-Path $run 'wsi.csv.bin') (Join-Path $run 'wsi.csv')
        if ($LASTEXITCODE -ne 0) { throw 'Vulkan receipt export failed' }
    }
    Copy-Item -LiteralPath (Join-Path $run 'game/out/public-probe.zip') -Destination (Join-Path $run 'game/public-probe.zip')
    $captureExitMs = if ($TransitionCard -or $CampaignFrames) { 60000 } else { 30000 }
    if ($presentMon -and (!$presentMon.WaitForExit($captureExitMs) -or $presentMon.ExitCode -ne 0)) { throw 'PresentMon did not complete successfully' }
    if ($loss) { [void]$loss.WaitForExit(1500) }
    Write-Output "Completed $Label with PLAYER $runtimeDigest"
} finally {
    if ($job -and $job.State -eq 'Running' -and (Test-Path -LiteralPath $statusFile)) {
        $null = New-Item -Force -ItemType File -Path ($statusFile+'.cancel')
        $null = Wait-Job -Job $job -Timeout 8
    }
    if ($presentMon -and !$presentMon.HasExited) { $presentMon.Kill(); $presentMon.WaitForExit() }
    if ($presentSession) {
        $sessionState = & logman.exe query $presentSession -ets 2>$null
        if ($LASTEXITCODE -eq 0) { & logman.exe stop $presentSession -ets | Out-Null }
    }
    if ($loss -and !$loss.HasExited) { $loss.Kill(); $loss.WaitForExit() }
    if ($job -and $job.State -ne 'Running') { Remove-Job -Job $job }
}
