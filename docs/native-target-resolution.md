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

For CT24 and CT32 additive or subtractive blending with a fixed source factor
up to 128, PABE uses two mutually exclusive passes per shape. The shaded alpha
before FBA decides whether the sample blends or replaces RGB. In CT32 both
passes respect the alpha write mask and store raw alpha with FBA applied.
For frame-only and depth-only alpha failure, the paired colour draws precede
one ungated depth pass, so both PABE branches get the same depth test. All
passes finish before the next shape. RGB-only alpha failure and other PABE
blend setups still fall back.

Untextured lines and points are rasterized as their discrete GS cells.
The exact scene snaps each cell's boundaries to the corresponding PC pixel
edges, so a fractional viewport does not invent or drop neighboring pixels.
The endpoint remains excluded for nonzero-length lines. Ambiguous rounding,
textured primitives and unsupported interpolants/depth remain on the original
path. The offscreen probe checks line/point coverage and color on both QHD
and a 2557×1439 target.

Identity point-sampled feedback sprites may read the same owned CT24/CT32
scene. The renderer snapshots the exact PC pixels in the draw's scissor
before each read, after all earlier draws. This preserves subpixel detail
and successive effects see each other's writes. Point-sampled sprites with a signed 1:1 UV translation can also read the
same target, if the source is in bounds and the original snapshot boundary
belongs to that one primitive. Mixed draws with a frozen GS batch snapshot
stay on compatibility; rereading freshly written pixels would change the
effect. A single 1:1 translated bilinear sprite with integer logical bounds
can also sample the owned PC scene when the original renderer marks its
input as an upscaled render target. It preserves the half-logical-pixel
shift in the GS sprite sampler. The copy includes the adjacent taps, and
CT24 texture alpha is resolved per tap before filtering. The filter admits
only phases exactly representable on a 1/256 physical-pixel grid, so
contraction in the interpolation cannot change its byte rounding. Rotation,
scale changes, wrap, other targets and unsupported filtering still fall
back. Movie admission is unchanged.

### Capture one useful Windows stretch

The compact audit records which source was actually sealed for presentation,
not just which candidate passed scene admission. It does not save screenshots,
shader caches or game data. Choose up to 4096 consecutive frame numbers.
The historical opening route hit a busy effect stretch around
25000–25500; use that window only if running the same route. An arbitrary
manual route needs a window covering the effect you actually want to inspect.

For a fresh build from this checkout, set the variable before launch. If
the launcher redirects native output, use the corresponding
`user-data/logs/ps2run_*.log` instead of the redirected file:

```powershell
$env:PS2_GPU_SCENE_AUDIT = '25000,25500'
& .\ArTonelico.exe *> scene-audit.log
Remove-Item Env:PS2_GPU_SCENE_AUDIT
python tools/summarize_pc_scene_audit.py scene-audit.log --frames 25000,25500 --require-complete
```

Use one run per log. The summary counts sealed PC and GS source frames,
ranks fallback reasons, and reports any missing interval explicitly.
`wide_source=false` is not an FMV classification; it also covers 4:3 or
unidentified source frames. This checks routing, not successful swaps or
pixel equality. Keep a few displayed-frame captures separately for visual
acceptance, rather than dumping video or building duplicate packages.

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
