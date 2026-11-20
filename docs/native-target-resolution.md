# Display-driven GS raster and supersampling

`PS2_RENDER_PERCENT=50|75|100|125|150|200` selects the native windowed GPU
renderer’s sample density. The public handoff is `100`; an absent variable
selects the internal legacy `PS2_SCALE` path. The raw headless/mirror path has
no drawable and still uses legacy scale. No `PS2_OUTPUT_WIDTH` or
`PS2_OUTPUT_HEIGHT` is needed: `PS2_WINDOW_WIDTH` and `PS2_WINDOW_HEIGHT` request
SDL client size, while the renderer receives the **actual drawable pixels**
through the existing surface attach/resize API. Black bars do not count.

## Exact PC scene and GS compatibility

For a supported scene, the PC renderer rasterizes the draws again into an
independent color/depth target sized to the active viewport and render
percentage. At 2560×1440 widescreen the scene target is 2560×1440 at 100%
and 3200×1800 at 125%. These are independent render samples, not the result
of resizing the GS picture. The GS grid below still services guest VRAM and
provides the fallback when a complete PC scene cannot be presented.

The PC path accepts eligible sprite-only widescreen pictures as well as
triangle scenes. A complete clear, a supported non-clear draw and the game's
queued non-movie widescreen decision are required for sprite-only promotion.
When scanout selects the previous framebuffer, that picture must still own its
color data and both source boundaries must permit the promotion. Clear-only,
unknown-aspect and known movie pictures do not gain a sprite-only path. Format,
texture feedback, aliasing and display-layout fallbacks still apply.

Use `PS2_GPU_SCENE_LOG=1` (optionally with
`PS2_GPU_SCENE_LOG_FRAMES=first,last`) to distinguish a sealed PC scene from
fallback. A drawable capture alone cannot distinguish them. The historical
readbacks below measure the GS compatibility lane or buffer; neither a marked
scene nor game-wide coverage can be inferred from its dimensions alone.

### Effect compatibility

On a CT24 scene framebuffer, GS destination alpha reads as exactly 128.
The native renderer can therefore use integer-equivalent add/subtract/copy
blend states when both resulting coefficients are representable by WebGPU.
Unrepresentable color equations, variable destination alpha and clamp-off
wrapping still fall back. CT24 draws using DATE write neither color nor depth,
so the renderer skips them rather than discarding the rest of the scene.

For a per-pixel alpha test with depth-only failure (`AFAIL=2`), an admitted
scene uses the existing ordered per-shape passes: color only on a passing
test, depth for either result. The original path remains the authority for
guest VRAM. The synthetic production shader probe checks overlapping effects
and depth ties before presentation at 2560×1440 and 2557×1439. It does not
certify effect coverage in the game.

The PC shader also applies SCANMSK to the logical GS row under each physical
pixel center. It is not a filter on the final image. A sprite that only
overwrites alternate rows cannot initialize a new exact scene.

For CT24 additive blending with a fixed source factor up to 128, PABE uses
two mutually exclusive passes per shape. The shaded alpha before FBA decides
whether the sample blends or replaces RGB. Processing both gates before the
next shape preserves depth ordering; other PABE blend or alpha-failure
configurations still fall back. PABE without ABE does not blend and does not
disqualify an otherwise supported draw or clear.

The field interaction marker's two retail sprites (source frame 8000, draws
617 and 618) use `ALPHA=0x8000000044`, modulated vertex alpha `143`, and a
bilinear T8 atlas with a CT16 palette and `TEXA` alpha `128`. Opaque texels
therefore retain a blend factor of `143/128`, not opaque overwrite. The
fixed-function UNORM blend previously clipped that factor to one.

For this stock sprite material on CT24, the native PC scene now evaluates
`clamp(Cd + (((Cs − Cd) × As) >> 7), 0, 255)` from the shaded sprite and an
ordered snapshot of the destination. It uses the existing shadow budget and
copies only the clipped sprite footprint. UVs, subpixel geometry and depth
are unaffected. The extra copy/pass is not used if the modulated alpha cannot
exceed 128; HD art, other blend equations and existing canonical fallbacks are
unchanged.

On Linux, the [offscreen regression](../tests/run_pc_scene_source_over_wgpu.py)
replays the recorded geometry and registers with a deterministic atlas using
the full production scene encoder and shader. It compares the sealed target
with signed integer GS blending of the separately shaded layers. With
`--baseline b9ac22f`, the 2560×1440 case has 26,334 incorrect pixels (maximum
channel error 27) before and none after. The two copies total 175,656 bytes
in that case. This is a renderer readback, not a full retail frame or a timing
measurement.

Untextured lines and points are rasterized as their discrete GS cells.
The exact scene snaps each cell's boundaries to the corresponding PC pixel
edges, so a fractional viewport does not invent or drop neighboring pixels.
The endpoint remains excluded for nonzero-length lines. Ambiguous rounding,
textured primitives and unsupported interpolants/depth remain on the original
path. The offscreen probe checks line/point coverage and color on both QHD
and a 2557×1439 target.

Feedback sprites may read the same owned CT24/CT32 scene. Identity point
reads snapshot the exact PC pixels after all earlier draws. The renderer also
admits single-primitive point translations and bilinear translations when
the source footprint and exact filter phase are known. It copies the whole
required source rectangle, including the extra bilinear taps. General UV
transforms, unproven aliases, other targets and incompatible batch snapshot
semantics still use the compatibility path. Movie admission is unchanged.

An additional path composites an already rendered, disjoint CT16 effect
surface into CT24 on the PC target. It samples the four actual GS subpixels
with the original sprite phase rather than filtering sample zero. Fractional
FST sprite edges use the GS's half-open logical-cell coverage, projected to
an exact PC scissor without moving the original UV map. The source footprint
must remain separated from the batch's color/depth writes. Near-unity tent
filters, decoded textures and shared frozen snapshots still fall back. The
CT16 source is still produced by the GS; `[at1-scene-ct16]` inside an audit
window counts the effect draws in a sealed PC picture, not successful swaps.

TEX1 metadata alone does not force a scene back to GS. If the setup always
samples level zero with the same filter as the native base sampler (for
example, fixed LOD K ≤ 0), it stays eligible for the exact PC scene. A
possible higher level, a different filter, or missing metadata still force
fallback. The GS backing path always receives the original TEX1 table.

### Material filtering

The exact PC scene applies up to 8× base-level anisotropic filtering to
eligible opaque, bilinear, depth-tested triangles. The shader follows the
projected texture footprint with at most eight bilinear samples. Original
direct-color textures require disjoint, non-rendered backing across the
whole texture; immutable HD replacements also qualify unless marked as
point-sampled art. Sprite and glyph sampling, indexed stock textures,
feedback, alpha-gated effects and the GS compatibility sampler are unchanged.
This does not add PC mip-level selection.

The anisotropy ratio decides whether to filter; the major-axis span sets the
tap count so adjacent taps on the base level are at most one texel apart.
An 8×2-texel footprint previously took four taps two texels apart and could
read only one phase of a repeating pattern. The denser sampling uses the same
span and eight-tap ceiling without altering geometry, UV centers, or assets.
It can cost additional taps on an already-filtered material. This is texture
sampling during native rasterization, not post-process sharpening.

The [offscreen anisotropy regression](../tests/run_pc_scene_anisotropy_wgpu.py)
(`--backend vulkan-cpu --baseline b9ac22f`, Linux with `wgpu-py` 0.33.0)
compares the same triangles and texture bytes before and after. In both the
original-format VRAM and replacement paths, the alternating one-texel channel
should integrate to 128: the old shader read 156; the repaired one reads 128.
The perpendicular authored bands retain 224 levels of contrast and identical
pixels. Unmarked, sprite, indexed, point and feedback controls are unchanged.
These are synthetic shader readbacks, not evidence that a particular retail
frame selects the filtered material path.

### Audit source routing over a Windows gameplay window

The packaged player accepts a positive inclusive range of up to 4096 source
frames. The audit records which source was sealed for display, not merely
admitted, and does not write screenshots or game assets. Choose a range that
covers the actual scene under test. This example uses a historical opening
route's effect-heavy stretch; a different playthrough can reach it at different
frames.

```powershell
Start-Process .\ArTonelico.exe -ArgumentList '--no-hd','--scene-audit','25000,25500' -Wait
# Use this run's user-data/logs/launcher-<PID>-<tick>.log from the launch result.
python tools/summarize_pc_scene_audit.py user-data/logs/launcher-PID-TICK.log --frames 25000,25500 --require-complete
```

Use the tool from the matching SOURCE checkout and replace `PID-TICK` with the
actual log filename. If a different `--user-data` directory was selected, use
its `logs` directory. Reported raster extents are source sizes, not successful
swaps or pixel parity. The summary counts PC and GS sources, groups reasons for
using GS compute, and reports missing frames. `wide_source=false` covers 4:3
and unidentified sources as well as movies; it is not an FMV classifier.
Inherited debug environment variables remain cleared; use the explicit option.

## Cold raster grid, live output rectangle

At device startup, fit the drawable to the current 16:9 or 4:3 policy. Multiply
both fitted dimensions by the percentage and round up. Use the smallest
integer GS grid that covers both target dimensions on the title’s normal
640×448 raster, limited by the device and the existing 6× renderer cap. The
percentage is a **target minimum before quantization and caps**, not a promise
of exact raster dimensions or a guarantee on every device.

At game scanout the renderer uses DISPLAY’s actual source size and source-bound
aspect, and logs distinct sample dimensions separately from output size. If a
mode repeats field rows, those do not count as new detail. A late host resize,
DPI change or queued DAR change updates the viewport and resolve immediately;
it does not reallocate GS VRAM or change its sample layout. Restart at the new
drawable/percentage to select a different grid. Late output growth can outgrow
the original grid. Historical AT1 gameplay logs show `SetGsCrt interlace 1 mode
0x2 field 0` (not the runtime’s row-duplication mode); packaged live-game visual
acceptance is separate from the offscreen test below.

| QHD widescreen request | Grid (if supported) | GS raster for 640×448 | Minimum scratch binding/buffer limit |
| --- | ---: | ---: | ---: |
| 50% | 2× | 1280×896 | 32 MiB |
| 75% | 3× | 1920×1344 | 72 MiB |
| 100% | 4× | 2560×1792 | 128 MiB |
| 125% | 5× | 3200×2240 | 200 MiB |
| 150% | 6× | 3840×2688 | 288 MiB |
| 200% | 6×, capped from 8× | 3840×2688 | 288 MiB |

The GS re-rasterizes geometry at independent sample positions; this is not a
640×448 image enlarged by a display filter. `SCALE` specializes the compute
shaders, tiles and swizzled per-texel sample layout. Scratch costs `8 MiB × S²`
(two display fields plus copy/snapshot); GS VRAM and its large readback each
cost `4 MiB × S²`. Those figures exclude caches, transient work and the surface.
The automatic lane logs any clamp to the highest permitted grid, including
limits preventing the 100% target. Buffer limits do not guarantee free memory.

## Shipped PLAYER: independent QHD readback

The Windows EXE extracted from `ae0d970` PLAYER (SHA-256 `71ebe4103bbbbcbeea6c2deb3069967276a1b660eb05935f518044d833020eed`) read a saved 2560×1440/16:9/100% configuration. Neither resolution nor render scale was passed on its command line. At forest frames 8000 and 8620, pre-blit readbacks were 2560×1792 and the final full-window viewport was 2560×1440. At frame 8620, 142,525 original pixel footprints had an internal channel range greater than eight levels *before* presentation. The final PNG was byte-identical to the separately built first-save candidate on the same route.

For a negative control, the candidate rendered the same scene with an explicit 1× grid (640×448) to the same QHD window. At frame 8620, that enlargement differed from the 100% output in 2,211,115 pixels by more than two levels in at least one RGB channel. At 125% the raster was 3200×2240; the QHD result differed from 100% in 70,018 pixels at the same threshold. Both controls used saved settings, not command-line scale overrides. These are measurements of rendering, not proof of higher-resolution source artwork.

## Windows retail check at QHD

Windows x64 `25e4b47` (RX 6800 XT, DX12) cold-booted the component install without ISO. Three launches used the identical card and controller script. At forest frame 8000, independent captures read both the GS buffer before the final blit and the actual submitted 2560×1440 drawable. Changing only render percentage produced:

| Target | Captured GS | Captured drawable | Logical 640×448 pixels with >8 channel levels of variation among GS samples |
|---|---:|---:|---:|
| 50% | 1280×896 | 2560×1440 | 93,838 |
| 100% | 2560×1792 | 2560×1440 | 133,955 |
| 125% | 3200×2240 | 2560×1440 | 144,169 |

The final wide viewport was (0,0,2560,1440) in all three captures. Compared with 100%, the 50% and 125% final frames differed by more than two RGB levels in 865,909 and 44,980 pixels respectively. This is a pixel readback, not an FPS benchmark: readback itself stalls the renderer. Subsample variation in a textured retail scene is not exclusively edge coverage; the independent flat-colour triangle test below isolates that case. At frame 12140 the 100% build also displayed the full Russian focus-loss rollback message in the in-game menu.

## In-game render-percentage handoff

In the `ae0d970` Windows player, the **in-game System → PC settings** page showed 2560×1440; its Display page showed 16:9 and 75%. On the same run both the forest (frame 8000) and the selected Render row (frame 12140) yielded an actual 1920×1344 pre-blit buffer and a full 2560×1440 drawable. A Right press displayed a pending `100% *` without changing the active raster. On loss of focus the timed preview returned to 75%; the INI and isolated card remained unchanged. This run verifies editing and rollback, not live grid replacement or successful persistence of that edit.

On Windows build `ffd23bc`, two cold starts read isolated player settings at 2560×1440 and 16:9, with `render_percent=100` or `125` and no resolution/scale command-line override. At source frame 12140 the actual System → PC Settings → Display page showed the respective active percentage. A single Right (100→125) or Left (125→100) on the Render row changed the displayed draft and marked it with `*` by frame 12320. Neither unconfirmed edit touched the INI or the running GS grid. All ten final-drawable captures were 2560×1440; the active scene rasters were 2560×1792 and 3200×2240 respectively. At matched forest frame 8000, 45,056 output pixels differed by more than two RGB levels. This is a scene difference, not an assertion that every changed pixel is an antialiased edge.

`tests/system_settings_host_cpu.cpp` separately exercises Preview → Keep at QHD, checks that the INI stays unchanged during preview, then verifies that only the kept render target becomes 125%, with the saved QHD window dimensions and 16:9 aspect intact. The test uses the production host transaction with a controlled window boundary; the menu screenshots show draft editing, not the Keep action.

## Coverage resolve, not MSAA

The display kernel keeps the GS samples. The blit integrates their exact pixel
coverage wherever either axis reduces within 8:1. A unity axis is unfiltered;
in a mixed case the enlargement axis blends only where an output pixel crosses
a sample boundary. Exact unity takes the matching sample. Extreme shrink uses
the existing bounded fallback. Without any reduction, ordinary enlargement
still uses the chosen presentation look. The optional image-space edge filter
is separate from the supersample resolve.

The GS compatibility resolve does not introduce replacement VFX or change guest camera,
texture sampling, blend/depth, pixel-art or deinterlace rules is introduced.
Low-resolution art and video remain limited by their source detail. The new
filter operates after compositing, preserves existing previous/current field
selection, and does not feed back into render targets or raw GS captures.
Raw captures still use their established format and active GS scale, not the
host viewport or coverage filter; headless captures keep legacy sizing.

## Reproduce the native raster witness

From the project root on WSL, use the shared Windows llvm-mingw/wgpu-native SDK,
a Windows Vulkan adapter and the workspace Python (NumPy/Pillow):

```sh
/home/xipong/agent-work-main/scripts/agent-storage run --task at1-render-offscreen \
  --keep out/render-percent.json --keep out/legacy-1x.png \
  --keep out/qhd-100.png --keep out/qhd-125.png --keep out/qhd-vs-legacy-diff.png -- \
  /home/xipong/agent-work-main/scripts/agent-python tests/run_render_percent_wgpu.py
```

The fixture dispatches the complete production `raster` and `display` WGSL
using a production triangle record and GS swizzle tables, then runs the complete
production `blit` into an offscreen texture. The 1×, 4× and 5× cases use the same
triangle and same 2560×1440 output. Readback proves distinct edge samples before
presentation and compares every resolved RGB pixel with an independent rational
area oracle (≤1 LSB). The extra cases cover mild mixed shrink/grow and bit-exact
unity. The PNG difference isolates edge changes, not framing or whole-image
shifts. It uses synthetic geometry, not a retail image, timing run, or VFX test.

The older `tests/run_native_blit_linux.py` fixture independently covers the
unchanged legacy shader lane, including distinct previous/current fields,
legacy mixed-axis and extreme fallback, and unity-X detail. It needs wgpu-py;
its `--out` should be pointed into the owned test directory.
