# Windows PLAYER baseline for native ownership changes

Use matching extracted Windows players from the base and candidate commits.
Record both exact source commits from the build receipts. Start each run with
its own copy of the **same** memory card and player settings. Never use a
personal live card for repeatable scripted input. Keep the window size,
WGPU backend, present mode, game data, game speed, audio device and input
sequence the same. Use original art with `--no-hd` unless testing a particular
HD pack; record the language and pack choices separately. A selected resource
manifest owns its texture choice, so configure original textures in that
manifest instead of combining it with `--no-hd`.

Start with the first playable field, a dialogue with the advance arrow, a
battle from entry through one action and return to field, and System → PC
settings → Back. Repeat a short route after an ordinary save and reload.
Choose actual source frame numbers on your route; the example numbers are not
assertions about when a given scene appears. Save the exact command, including
any repeatable `--press` arguments, with its exit code and launcher log.

## Visual and source evidence

From each PLAYER, with a fresh directory under that run's user-data:

```powershell
New-Item -ItemType Directory -Path qa-visual/present
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-visual','--profile','desktop-qhd','--widescreen','1','--frames','8600','--scene-audit','8000,8500','--present-frame','8400','--present-dir','qa-visual/present'
```

Use the existing source checkout's `tools/summarize_pc_scene_audit.py` with the
launcher's log, matching range and `--require-complete`. The route audit
distinguishes native scene from GS compute, not which rendering producer ran.
Check the actual drawable PPM for art, positions and crop. For a HUD producer
change additionally verify the original family's packet builder no longer ran
(using that change's owner-specific counter or exact trace). Run the no-change
4:3 control separately. If a requested drawable was never presented, no PPM
is written; a raw GS snapshot is not a substitute.

### Triage short visual regressions

From a gameplay clip, keep a short interval on both sides of the symptom and
note the build, route, language, source pack and the action that triggers it.
Video time is not an EE tick or a presented source ID. Use the clip to locate
the event, then sample neighboring sources with `--present-frame` and the
scene audit. Compare JP and RU with original art before enabling optional HD
or locale textures; compare lossless crops at the same pixel coordinates.

| Visible symptom | First evidence to collect |
| --- | --- |
| Entire battle map flashes or narrows | Match the fitted rectangle and bank to the presented source. A missing source, an authored flash and a switch to GS are distinct. See the [scanout census](../rendering/scene/native-scanout-census.md). |
| A floor, pipe, character layer or side area alone disappears | Check its authored geometry, material identity, and lifetime in the previous and next source. A full-width PC frame can still lack one layer. For arena layers see [the original writer boundary](../rendering/widescreen/native-scene-side-clip.md#что-срезало-пол-и-где-его-переносить). |
| A splash shows a square, or one texture is unusually blurry | Compare decoded source color **and alpha**, the artist's intended edge, UV/atlas bounds and the effective sampler/blend in the actual draw. Check another consumer of the same material contract before changing it. |
| A label or speaker name jumps or changes face for a frame | Bind the affected rectangle to its actual title, name or dialogue owner. Count live native draws and old glyphs separately; successful text commit alone doesn't prove the player saw it. See [native UI typography](../ui/typography/native-ui-text-consumer.md). |
| Camera is too close | Identify the exact scene and whether it is free field play or an authored cut. Compare JP framing; change the camera owner before projection, not the final image. Check picking, clipping and the next cut. |

A native migration is done only when the ordinary PLAYER submits the new
owned draw and the corresponding old raster no longer executes. Keep control
animation, order and the remaining consumers' data correct; an image with
`route=pc` does not in itself prove legacy retirement.

## Timing in a separate run

Repeat the same route without capture, readback, scene audit, dummy audio or
`--no-limit`. Create the isolated user-data directory first and use a new
output name. Both compared revisions must support `--frame-timing`. For
changes after the initial roadmap draft, `143f615` is the first candidate
with this launcher option; do not compare a timing trace captured later
against a visual capture or infer main-branch timings from it.

Use normal pacing for visual checks too. Serialize test windows and avoid
overlapping a GPU/CPU measurement with a build. If a short diagnostic explicitly
needs `--no-limit`, set the JSON boolean `"allow_unpaced": true` for
[`windows_private_launch.ps1`](../../tools/windows_private_launch.ps1). The
private runner otherwise refuses the launch before starting a child. This does
not change the public PLAYER's options or the display FPS cap.

```powershell
Start-Process .\ArTonelico.exe -Wait -PassThru -ArgumentList '--no-hd','--user-data','qa-timing','--profile','desktop-qhd','--widescreen','1','--frames','8600','--frame-timing','qa-timing/frame-timing.txt'
```

Use `tools/compare_frame_timing.py --before BASE.txt --after CANDIDATE.txt
--range 8000:8500 --output comparison.json` on matched logs. The samples are
**source refresh intervals**, not time between GPU presents or GPU time.
Retain the production `[window-stats]` output independently for native
presentation statistics. For texture streaming, measure cold first appearance
and a warm revisit separately, checking that stock artwork shows while a
replacement is pending. Do not attribute a different path or a different
scene to frame pacing.

### EE/VU/render handoff and snapshot attribution

Use a separate bounded diagnostic run with `AT1_RENDER_TAIL_TRACE=8000:8120`
in the player's process environment (choose markers on the matched route).
Keep normal pacing; do not combine with `PS2_HITCH_LOG`, which can switch the
submit path, or VU verification, which runs the reference interpreter too.
Use the existing tail trace for the render message, worker drain,
indexed-fence wait, encode, submit, acquire and present.

- `ee-vu-fence`: EE tick; `a` is the fence sequence observed before posting.
  This span includes enqueue and waiting for the VU to **publish** earlier
  output, not GPU completion.
- `vu-message`: next expected present marker, not a presented ID; `a` is queue
  message type, `b` is payload bytes. VIF1 intake, writes and PATH3-idle entries
  are recorded only at 100 μs or more; fence entries are always recorded in
  range. A deferred MSCAL may execute during PATH3 idle.
- `scene-source-copy`, `scene-destination-copy`, `scene-exact-z-copy`:
  recorded scene-encoder copy counts in `a` and logical bytes in `b`. Sum
  across encoder calls for the same render marker. The shared interval is
  CPU recording context, not GPU copy time or an interval to sum across
  planes. Transfer, authored and presentation copies are not counted here.
- `scene-bind-groups` and `scene-texture-import`: creations/misses in `a`,
  reuse/hits in `b`. An import cache hit does not consume a physical
  submit-budget charge; no CPU duration here is a GPU timing.

Correlate these spans on the monotonic timestamp, not by assuming that an EE
tick, marker and displayed frame are equivalent. Report source intervals and
physical display timing from the separate uninstrumented run.

For an audio change, use a separate normal-audio run; record the selected cue,
one pause/resume and stop, and retain continuity and reset evidence. An
isolated mixer fixture or a shared ADMA counter alone does not establish
producer-to-device ownership. Derived caches and pending work must be cleared
on load/reset or rebuilt from verified saved inputs; no new save-state format
is needed for transient diagnostics.

Record failures and untested steps explicitly. A successful Windows build,
image readback, or synthetic replay alone is not an accepted gameplay run.

### Scene continuity and state replacement

Motion endpoints are derived from the live scene, not game saves. ELF
replacement, the machine state boundary, and DMAC reset retire both
snapshots and unfinished source transactions. A later run needs two new
consecutive endpoints; an address or source frame repeated after reload is
not evidence of object continuity. Ordinary memory cards remain unchanged.

### One isolated motion witness

Use a fresh isolated user-data directory and Japan retail/original art. A
private replay requires the source evidence JSON and a stop after the
selected VBlank. For the optional comparison image use the original raster
grid, not the QHD timing profile; the probe reports only its qualified sprite
target/crop, not the final window.

```powershell
New-Item -ItemType Directory -Path qa-motion
.\ArTonelico.exe --user-data qa-motion --language japanese --no-hd --profile custom --width 640 --height 448 --render-percent 50 --frames 8500 --scene-capture qa-motion/scene.json --qa-scene-replay 8400 --qa-midpoint-output qa-motion/midpoint.ppm
```

The VBlank is a renderer boundary, not a claim about the scene on a
different save or input route. Use a boundary where the same sprite appears
in both consecutive source frames. A refused candidate must not write a
comparison image. Do not mix this readback run with timing measurements.
