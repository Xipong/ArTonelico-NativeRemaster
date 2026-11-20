# Whole retail title backdrop

The authenticated menu AOT stage binds only `2D3504 → 2D3464 → 134C34 → 1345E8`.
`1345E8` is shared with gallery/other image producers, so neither a matching
texture size nor a consecutive draw count can activate the title path. The EE
executes the original DMA and GIF packet builders for the first iteration
(or the complete neutral transfer). The render queue stages those PATH3 bytes,
checks every captured tile and both ordered sprites before replacing either,
and acknowledges only after whole-layer emission. AOT skips the remaining
strips only on that ACK. A mismatch, blocked transfer, overflow, or intervening
queue operation replays the saved original packets in order. An accepted
request retains the authored GS register state and packet order but does not
send the retail tile pixels to WebGPU. It still pays for the captured EE→render
DMA and staging copy; those costs are not measured by the host-upload counter.

- Source upload templates `133D20 → 134D6C → 134DE8` place 16×16 RGB24
  rectangles, not linear 640-wide bytes. `134FC4` advances 768 bytes for each
  rectangle; the title helper reconstructs the 40×28 tile grid once per image.
- In a fade the old chain bank (`*(58E058) + 0x34A00`) is followed by the
  current bank (`+0x4FC00`) with the original RGB tint and clamped animation
  alpha. The one-layer path uses only the current bank. The active neutral
  bank is selected by the original framebuffer bit. Each bank's original DMA
  tags provide the pixel source: check every tile destination, REF extent
  and contiguous address, including strips that would be skipped after ACK.
  Do not guess the picture from a neighboring animation-buffer offset. The
  texture payload excludes tint and opacity, so they do not invalidate content
  reuse. CT24 TEXA, TEST,
  ALPHA, and clipping still belong to the original packet. The renderer uses
  a resident whole-image GPU storage payload, not 14 texture allocations or
  a pinned former strip interior edge. Only the outer image borders clamp.
- The old neutral transfer has RGB-only writes to DBP 0 with DSTY 0 or 448.
  Those two targets correspond to FRAME pages 0 or 140 at logical Y=0. The
  whole-image neutral path preserves coverage without tint, blending, or depth.
- The logo, Press Start and selector remain separate later draws. None of
  their resource bindings, input hooks or authored positions are changed.

## Verification

```
AT1_ELF=game-data/boot.elf AT1_TITLE_AOT=/path/to/pinned/pre-menu-aot \
  python -m pytest -q tests/test_title_backdrop.py tests/test_title_strip_sources.py
# Use the existing pinned WebGPU SDK; no game or swapchain is opened.
agent-storage run --task title-wgpu -- agent-python tests/run_title_backdrop_wgpu.py
```

The CPU tests use exact retail AOT, packet templates and initialized descriptors
from the ELF. The AOT/GIF witness executes the authored tile-chain writer,
sprite writer and bank flush into the production GIF and GS consumers, with a
recording GPU and controlled EE/queue boundaries. It covers two layers, one
tinted layer, neutral copies to both pages, and whole retail fallback on
authored TEX0/second-alpha/direct destination mutations, an unrelated caller,
and interrupted or blocked capture. Repointing all refs in the current bank
to a different valid image still commits a whole layer; mutating only a REF in
the last strip refuses and preserves every retail draw. The offscreen test
separately exercises the GPU with controlled colors rather than packaging retail art. On the
RX 6800 XT Vulkan offscreen path, a horizontally and vertically shifted,
fully opaque layer with blue tint crossed all 13 former strip borders in the
continuous 1280×896 PC raster. The test also verifies the neutral copy against
the original GS transfer and the order of two layers and the menu, with one
host upload per unchanged image. The GS comparison uses the original 1× lattice;
this is not an additional live title route. Receipt:
`logs/agent-runs/at1-title-one-shift-wgpu-cleared-396c60769eb3476a8361cf8b1b14f0c6/`.

A second one-layer test compares the original 14 CT24 uploads and sprite draws
against the whole-layer draw through production WebGPU code. At 640×448 on
Vulkan/llvmpipe, every RGB pixel matches with a (+7, +11) offset, a blue
multiplier of 77/128, and either point or bilinear sampling. Both draws keep the
foreground above the backdrop. Changing tint, offset or filter does not
re-upload the unchanged material. This uses controlled colors, not retail art.
Receipt: `logs/agent-runs/at1-opaque-title-original-rgb-bb10e5e0599d471894d5ffcb7e30692b/`.

For an authentic asset comparison, pass `--source-rgb /path/to/tile-major.rgb`
with `--source-sha256` from the asset producer receipt. The runner checks the
size and hash before compiling, feeds the very same pixels to both renderers,
and saves lossless `point-*` and `linear-*` PPM pairs under
`$AGENT_OUT_DIR/title-comparison`. It does not alter the rest of the synthetic
neutrals/transitions. For the optional-input contract, a non-retail test image
produced two identical pairs and its wrong hash was refused before rendering:
`logs/agent-runs/at1-title-input-ab-test-fad9be1e45494def9ce6dbfa16d2fbd2/`.

At normal shutdown, `[native-title]` reports separate one/two/direct
admissions, emitted whole layers and byte-content hits/misses. The bounded
`[native-title-io]` rows report each material's actual host upload, encoded
resident fill and encoded resident read counts. Reusing one payload within a
single GPU submission needs neither a new host upload nor a redundant copy.
These counters do not assert GPU completion or a visible presentation. `17+`
is the diagnostic overflow bucket for successive distinct content versions.
Do not enable `PS2_TRACE_DRAWS` or `PS2_TRACE_GSSEQ` for this A/B: those raw
GS diagnostics deliberately keep the original title packets and DMA.

## Historical Windows evidence (before GIF capture/ACK)

With retail media, the RU opening locale, no HD, 2560×1440 at 4:3, and FIFO
latency hint 1 on RX 6800 XT, build
`77f9203a8e63ed0b53520da3343f6ae12651bd450ee51b98efe24c7399bdf8da`
completed all 4,200 EE refreshes without image readback. The runtime admitted
2,078 two-layer frames, emitted 4,156 layers, and reused identical content
4,151 times. Each of the five material IDs recorded one host upload and one
resident fill. This route had no positive single-layer or direct admissions;
those are separate from the two-layer evidence. There were 4,247 successful
app presents with no failed calls. The last 240 intervals had p95 17.90 ms and
p99 18.71 ms, but an earlier 12.65 s stall was logged; the steady tail does not
establish a hitch-free run or physical display scanout. Receipt and full
sample set: `logs/agent-runs/at1-title-idle-pacing-ba19030ecaaa4d4da6c464cb8da2d4fb/kept/out/public-probe.zip`.

The separate System route recorded 21,439 → 4,288 *total* GPU upload dispatches
before/after over 2,570 EE refreshes. One requested exact capture (990) was
missed in the instrumented run, so the probe exited 2 despite successful game
shutdown and 2,597 app presents without failures. The capture run is not an
FPS benchmark. Receipt:
`logs/agent-runs/at1-title-uploads-verify-85c4e46055bb47ee994e5b6948c06fef/kept/out/public-probe.zip`.
Two independent reviewers accepted the artwork and foreground order on
unchanged 1:1 pixel crops, but the crop pairs alone did not show an obvious old
seam. See [the PC System comparison](native-system-menu.md#native-pc-page-rendering-in-current-source)
for the lossless crop archive.

The next source diagnostic logs bounded `[native-title-source]` refusal reasons
only for the exact authenticated return chain. The linked 3,000-refresh rerun
(`logs/agent-runs/at1-title-branch-live-a19e0da073c3436dae16594e2c39c473/kept/out/public-probe.zip`)
had no authenticated one/direct refusals and no positive one/direct draws.
That does not establish whether other callers of the shared function used
its original one/direct branches. A repeat stall near EE 1,311 spent 5.64 s
processing one GIF message and 1.48 s in the adjacent present message, with
roughly equal render-thread CPU time. This particular older run did not
attribute the time to a specific graphics variant. See [the matched FXC/DXC
run](presentation-timing.md#same-windows-executable-fxc-versus-app-local-dxc)
for measured cold variant creation.

The first strict Windows transaction rejected an authenticated two-layer
stream at quadword 4,167 of 8,351: actual one-loop PACKED `A+D, A+D`
(`2000000000008001 / ee`) before the sprite, rather than the assumed
one-register setup. The exact renderer now admits this tag only if **both**
registers pass the existing environment whitelist. The original AOT/GIF
fixture admits ALPHA+TEST, and rejects the same tag if either write targets
PRIM. It leaves every guest upload and draw on the original path on refusal.
The specific failure is in
`logs/agent-runs/at1-title-packet-first-diff-12888c8a9d834d2b82c829018dc64023/kept/out/public-probe.zip`.

With the PACKED shape accepted, the next DXC Windows run finished 2,570 EE
refreshes and admitted 30 two-layer transactions. It drew 60 whole layers
from one uploaded material (59 content hits, one resident fill, 29 reads).
Later transactions refused earlier, at the first RGB24 tile (qword 7), when
the payload was compared to a presumed animation-buffer address. This run
missed the requested frame 1530 and is partial runtime evidence, not a visual
pass. The source now follows the validated DMA chain instead. Receipt:
`logs/agent-runs/at1-title-packed-env-live-a0b5461412904ecba016ef13a8f31222/kept/out/public-probe.zip`.

## Windows capture with the original DMA source

Build `cd908c13891524bd20ada27bbb32508e466997e4b490a213800eedcccfb3de42`,
RU opening, no HD, DX12/DXC, RX 6800 XT and QHD 4:3 FIFO1: 2,570 EE
refreshes, game exit 0. The title validator reported no refusals. The game
submitted 601 two-layer title draws (1,202 complete layers, five changed
materials, 1,197 content hits). Each of the five images uploaded and filled
resident storage once. No positive single-layer or direct call was observed
on this route; they are covered by the AOT/GS/GPU fixtures above.

The reason this route keeps using the two-layer branch is in the original
title producer: `2D3464` resets opacity to 0 and selects step 4 every 30 draws.
`1345E8` advances it by 4 per call and requires 128 for the opaque branch;
the ordinary title cycle reaches 120 before restarting. The replacement does
not shorten that fade to manufacture an opaque live admission. The AOT
fixture also advances an authored `124 + 4` to the opaque branch and checks
that `128 + 4` clamps without moving the established foreground order.
The pinned title's four phases all draw through `2D3504`; returning from
System, Extra or canceled Load resets the backdrop counter before drawing.
Start changes the foreground phase, not that counter. The exit transition
through `2CDCD4` can reach 128: it uses the composited framebuffer snapshot
from `134420` and returns from `134C34` to `2CDD34`, not the title's `2D34F0`.
That is a distinct producer, not a way to exercise the title's one/direct
branch through normal input. Keep the source guard and the authored timing.
The extended RX 6800 XT offscreen test renders six alpha samples from 4 to
128 on separate shifted pictures. At 1280×896 it checks an independent color
ramp on both sides of all 13 old joins, the open area outside the moved
backdrop, the switch to one layer at full opacity, and exactly one host upload
per original image over the sequence. It is a production raster test with
controlled pixels, not a video capture of title motion. Receipt:
`logs/agent-runs/at1-title-fade-wgpu-09de795626174c20a2638abc4b9d6024/stdout.tail`.

The 1530 Press Start and 1850 System selector drawables match their respective
original-strip captures byte for byte; so does frame 2460 against the same
PC Settings page on the DXC baseline. This is an original-draw-path comparison
at the same PC output scale, not a picture obtained from a PS2 video capture.
It shows no visual regression on those stills; the baseline already contained
the old local seam mitigation. The renderer's controlled shifted-layer test,
not the still pair, directly checks all thirteen former joins. The capture
probe missed exact frame 2040 and returned 2; eight other frames were saved.
Both independent reviews of the unscaled Press Start and System crops
accepted the artwork, color transitions, logo/menu order, and selector
highlight. Neither detected an obvious seam in either side of the A/B;
these captures do not demonstrate removal of a visibly reproduced seam or
verify moving footage. Crop archive:
`builds/ArTonelicoNative/private/evidence/title-dma-1x-ab-20261120.zip`.
Do not use this capture run as a pacing benchmark. Receipt:
`logs/agent-runs/at1-title-dma-frames-08d7d35a02b64c93b0936bbc1a72a38f/kept/out/visual/public-probe.zip`.

## Exact live comparison route

The same-executable A/B on Windows used bounded `--qa-title-original` to
leave the original strip producer enabled in just the control. SHA-256
`ab1979d39ba2a9b6a2ae2804388fcd176f50b5ab5b56bd476e97618922667ac5`;
1920×1080, 1440×1080 fitted 4:3, DX12/DXC, FIFO1, RU opening without external
HD, fresh card, and `1190:circle:6`. Both game processes finished normally.
The whole route rendered 327 two-layer title pictures (654 layers), with
five byte-content misses and 649 hits. The `[native-title-io]` rows show one
host upload and one resident fill per image, plus 619 resident reads across
the five images. `tools/compare_title_motion.py` requires these per-material
upload/fill/reuse checks independently of the draw and content-hit counts;
the per-material rows are in the comparison report. No one-layer/direct
admission was observed live.

Every fourth EE refresh from 1450 to 1610 was requested. All 41 were
captured in the whole-layer run; eight were superseded before capture in the
original run. All 33 matched samples are distinct animation pictures and
match exactly in full-drawable RGB. Two independent reviewers accepted the
1:1 PNG crops across different phases for seams, color/tint, opacity and
logo/text ordering. The sequence covers sampled transition phases, not
physical pacing or the unsampled intervals. The original control already
includes the older local seam mitigation; this result is not a reproduction
of old visible seams followed by their disappearance.

The comparison report and separate lossless 1:1 snippets (PNG and animated
PNG) are in `builds/ArTonelicoNative/private/evidence/title-motion-1x-ab-20261120.zip`.
Probe receipts and logs: `logs/agent-runs/at1-title-motion-sampled-32f155369fda4978ba7a79aa66682247/kept/out/motion-witness.zip`.

### Negative control for the historical seam

The same Windows executable `523aa9271949cd239c49a9ef106f2470e75f494f1685e5c8f80943c5bb6c7acb`
ran three QHD captures with `nemo.at1pack`: original strips, original strips
with the old **PC-scene** sampler mitigation disabled (`--qa-title-unclamped`),
and the default whole layers. The control logged the affected 640×32 CT24
draws. All nine matched live drawables were pixel-identical. The whole path
admitted 332 two-layer draws; each of its five textures uploaded once. This
does not reproduce the historical seam. The bypass does not disable the
GS compute shader's separate sample policy or force PC-scene selection.
The offscreen historical-sampler control in [render strip validation](render-strip-validation.md#результаты-проверок)
still covers a configuration that reproduces incorrect edge pixels.
Receipt: `logs/agent-runs/at1-title-live-with-seam-control-cd4fd6bb7cb44bc5aa2fbcc99014b3a2/kept/out/title-unclamped-ab.zip`.

For a positive reproduction, `tests/run_title_backdrop_wgpu.py` accepts
`--historical-pc` with the same private source options. This forces offscreen
selection of the production PC scene for both the unbounded 14 draws and the
whole draw. At 1280×896, point sampling, (+7,+11) logical offset and the same
blue tint and foreground, 16,398 RGB pixels from the strip path disagree with
an independent continuous-source oracle, all around the 13 internal joins.
The whole draw matches the oracle everywhere and still needs one host upload
for this material. This uses a patterned test source; it reproduces the
mechanism without demonstrating its severity on the original artwork.
Receipt: `logs/agent-runs/at1-title-pc-raw-oracle-91abb55d26df4ae9bc515bad847615a9/`.

The same test reproduced the issue on **actual retail art**: `TITLE_BG1.ipu`
(ID 170) was authenticated in the RPK and decoded/packed by the original ELF
instruction slices with real IDEC output. With identical pixels and authored
strip geometry, the shifted/tinted one-layer output matches the PS2-style
14 draws at all 640×448 pixels (point and bilinear). At 1280×896 the old
PC sampler differs from the continuous point oracle at 16,258 pixels, all
on the 13 joins; the whole image has 0 differences. The old horizontal lines
are visible in the unscaled crop, unlike the diagonals and shading shared
by both. Both independent visual reviewers observed the lines only on the
historical PC crop and found no visible loss of pattern or tint against the
1× reference. The one-layer material uploads once. These are controlled draws
with retail pixels, not a change to the title's authored timing or a live
one-layer state. Decoder provenance:
`logs/agent-runs/at1-retail-title-bg1-e612d2c39379461787b7e2efe1ac3016/kept/out/provenance.json`.
Comparison report and both lossless crop pairs:
`logs/agent-runs/at1-retail-title-bg1-ab-fb3719636d0b428d96b65ad8fa84152a/kept/out/`.

### QHD stills and options route

Reuse the same retail media, fresh card, 2560×1440, 4:3, internal 4×,
`--skip-opening 1 --press 1190:circle:6 --press 1570:circle:6 --press 1770:down:6 --press 1910:circle:6`.
The checked first-batch before-captures are archive members of
`logs/agent-runs/at1-title-system-route-2a280d7345cc450f855359dd8a618987/kept/out/public-probe.zip`:

| Original member | Compare to candidate at same frame |
| --- | --- |
| `present_01530.png` | Press Start: art, logo, inscription, framing and visible banding. |
| `present_01850.png` | Selector with System highlighted: layer opacity and foreground order. |
| `present_02040.png` | Original System page: navigation and no title layer leaking to another screen. |
| `present_02460.png` | New PC options: unchanged content/order. |

For a stronger seam comparison, separately match the FIFO capture route and
frame 720 from `logs/agent-runs/at1-title-scanout-ab-e26fa0e10fc0404b969eee13ee07a77c/kept/out/title-fifo-720.png`.
Use unscaled crops on both sides: viewport `(320,0)–(2240,1440)`, background
left of Press Start `(330,955)–(900,1055)` across the seam near Y=1028, and
right/below the foreground `(1800,1165)–(2220,1270)` across Y≈1234. Match
frame settings and phase, and compare the full-frame foreground positions and
opacity. Pixel equality near old strip boundaries is not an acceptance goal.
