# Passive source demand observer (QA overlay only)

Install only into a disposable exact-source baseline/candidate snapshot. Do not
apply this directory to the development checkout or commit it as production.
Use the same script and header for both arms; keep their manifest files.

```sh
python3 overlay.py /absolute/path/to/disposable-tree --manifest /absolute/path/to/observer-manifest.json --check
python3 overlay.py /absolute/path/to/disposable-tree --manifest /absolute/path/to/observer-manifest.json
```

The installer checks all required anchors before changing any file. The
version-specific adapters describe pending banks, a pending writer, or an
independent pending depth recipe, plus the removed baseline resize heuristic.
The recording-completion anchor is
bound to current-main source family `c7ca8fc7c90d6bec7495fdcfa16a2ee282d072cc`.
All event definitions are identical between the two arms.
It also records SHA-256 before/after for every edited/new source file. Apply any
separate QA/AOT receipt overlay independently and include its separate manifest.
This observer does not authorize or change an AOT receipt.

A build receipt used by `run_diagnostic.py` must explicitly bind this manifest
as `source_demand_diagnostic.observer_manifest_sha256`. Reused compiled objects
retain their original paths/commands and must have content-verified dependency
closures; adding the manifest to an unrelated executable does not instrument it.

Run the diagnostic executable with `AT1_SOURCE_DEMAND=1:<source_frame_cap>`.
For a complete 60,000-source route, use `AT1_SOURCE_DEMAND=1:60000`. A shorter
route should use its actual configured cap. Leave `AT1_SCENE_TRACE` and
`AT1_RENDER_TAIL_TRACE` unset; neither is needed. The ordinary scene-trace scope
only supplies source/epoch/output context. Its normal journal stays disabled.
The source-demand lane allocates 1,048,576 event slots at startup (104 MiB).
`AT1_SOURCE_DEMAND_LIMIT` may increase this to 4,194,304. Every log ends with
records, dropped, outside-range and contextless counts. The parser rejects
overflow or a missing shutdown summary rather than giving partial totals.

```sh
python3 summarize.py /absolute/path/to/baseline.log /absolute/path/to/candidate.log --json /absolute/path/to/demand-comparison.json
```

## Ordinary retail route

The installer, C++ observer and parser work independently of the optional
`run_diagnostic.py` adapter. Apply the overlay to a disposable build, run that
build's ordinary workload with `AT1_SOURCE_DEMAND`, and parse its shutdown log.

`run_diagnostic.py` requires an externally supplied route runner's authenticated card/input list,
private X11/PulseAudio service lifecycle, and AOT validation functions. It does
not use that runner's seed/replay/capture modes. Pass an existing invocation JSON
only to locate its shared libraries and Vulkan driver; diagnostic/capture state
is not inherited.

```sh
python3 run_diagnostic.py \
  --repo /absolute/path/to/repository \
  --route-runner /absolute/path/to/authenticated-route-runner.py \
  --build /absolute/path/to/diagnostic-player \
  --observer-manifest /absolute/path/to/observer-manifest.json \
  --generated /absolute/path/to/verified-generated-aot \
  --game-data /absolute/path/to/installed-retail-game \
  --card /absolute/path/to/original-route-card.ps2 \
  --runtime-env /absolute/path/to/known-invocation.json \
  --out /absolute/path/to/new-diagnostic-run \
  --lock /absolute/path/to/shared-retail-run.lock
```

Both runs use ordinary game time and independent presentation sampling. They
need not produce the same number of visual outputs. Compare demand distributions
in that scope; do not report an FPS difference or a fixed-output speedup.
The runner authenticates the executable, manifest, card, original retail data
and canonical AOT provenance, then records actual pad/EE checkpoints and normal
completion. It rejects internal source/plane capture, tail tracing or GPU query
logs. A fresh driver cache is used per arm.

One external ImageMagick X11 root screenshot is taken after the ordinary frame
log reaches EE frontier 2160. It records already presented pixels and does not
create a native source reader. The receipt explicitly says the displayed source
token is unknown; inspect the image to confirm the final route scene. This is
not an exact-source pixel proof. Source-resize/depth GPU fixtures and separate
retail correctness runs provide that independent evidence.

## What is observed

* Every actual source resolve, including a request whose pixels are already
  current, and direct materializer entries outside the source command loop.
* Which bank/plane was requested; which source bank was physically restored or
  replayed. A paint of a different bank is `preceding-bank-only`.
* Successful `OwnedScene::record` calls for direct source raster, retained source
  replay and independent visual output; successful source restore copies.
* Ordered operation kind (`VisualResolve`, `Copy`, `SurfaceResize`, etc.), plus
  motion-seed and explicit depth-export entry points.
* In the baseline resize only: a color transfer, a retention-only heuristic, or
  a depth transfer routed through a color resolve.
* Later explicit clean-color requests, admitted immutable color readers
  (including clean reads that omit a `VisualResolve`), and actual encoded
  display reads of source pixels, then recipe replacement/retirement markers
  when available.
* Acquired drawables, explicit successful/failed presents and actual unused
  texture releases on the separate WSI owner. A small independent atomic footer
  is read after that worker joins; it never appends to the graphics event lane.

The observer never constructs `draw_trace::Frame`, never starts tail tracing,
never changes reuse flags, never samples an extra scene, never requests a GPU
readback, and never holds scene/texture references. Events are scalar writes to
one bounded graphics lane. Output is deferred to the existing joined-owner
shutdown boundary. It adds memory/CPU overhead: **do not use these diagnostic
runs for speed measurements**.

Plane attribution is recorded after completed restore/replay and the final
shared-depth publication decision. A necessary color replay can also produce
current Z even when the request was only for color. A successful color-only
restore cannot. Private color used solely to evaluate a depth recipe never
creates a later-reader credit for a source color bank. The optional pending
color hint is not treated as the owner of the retained depth recipe.

The WSI witness checks `acquired = successful presents + discarded textures`
with zero failed presents. Discards are counted only after the actual unused
texture release in discard/configure/replace work. No extra Acquire, Present,
poll, query, queue wait or readback is introduced. This is separate evidence;
it does not change or relabel an earlier canonical gate that required
`acquired = presented`. That earlier run had one unaccounted acquisition;
discards were not measured in that earlier run. The later baseline diagnostic
counted zero discards. Its complete accounting does not resolve the earlier
run's unmeasured acquisition or change that gate's FAIL result.

## Exact limits of the claim

`record` counts completed recording invocations, not shader invocations, GPU
draws, source frames or equivalent full-screen work. Restore-copy is separate.
An explicit request is not by itself a proof that the request is minimal; the
old resize heuristic is deliberately reported separately.

`preceding-bank-only` proves that the bank had no direct request **at the moment
the old chain forced it to paint**. It does not prove that no future reader
exists. Later consumer attribution covers explicit source resolves, admitted
ordered color readers and display source-pixel reads in the recorded window.
An admitted reader is not a GPU completion fence. A recipe release/retirement does not
retire independently leased Vulkan reads. Therefore unconsumed cases are named
`no-observed-later-color-read`, with recipe-replaced, bank-retired-or-pooled, or
window-end-unknown boundaries. Do not shorten this to “never read”.

Later display reads must match both generation and retained recipe identity.
Displays without a retained recipe are counted globally, but are not attributed
to an older physical paint merely because the allocation generation matches.
Direct physical raster writers end that generation's earlier paint episode.
Private replay planes can borrow a color generation number without owning its
recipe. Their destruction never marks that source recipe retired. Retirement
markers are attributed only when the retained recipe identity also matches.

Contextless events are reported as source 0 and counted separately. Pointer
values identify intra-process recipes/depth owners; compare aggregate semantic
counts between arms, never pointer addresses. A successful PLAYER shutdown,
matching retail route/input/source milestones, valid AOT receipt and a clean
non-observer rendering comparison remain separate evidence requirements.
