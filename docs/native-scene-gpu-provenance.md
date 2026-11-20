# Source-bound final raster-command provenance

This diagnostic connects an admitted packed-sprite source to its final native
GPU command data. **It does not enable interpolation or prove GPU completion.**
Use the existing scene-capture option; GPU/HW/HD/profile paths outside the proven
compute route decline attribution without changing rendering.

The observer records the absolute primitive-word offset at the real `draw()`
append, while that sprite owns the GS dispatch scope. `flush_batch()` binds it
to the actual raster command and parameter index. It never uses whichever actor
happens to be active when an older batch flushes. After tile jobs finish and
`place_shapes()` applies the final arena relocation, the submit boundary checks:

- same submission owner, unique shape/source and exactly one batch binding;
- raster command, matching parameter index and nonzero dispatch/tile counts;
- exact final primitive base and in-bounds shape/setup ranges;
- source epoch still valid and sprite record kind unchanged.

Successful receipts own 28 primitive words, 40 setup words and 64 parameter
words. They are bounded at 256 records; failures and reuse are terminal. Original
command, shape, setup and parameter buffers are read-only to the observer.
The default path avoids capture allocation and guest simulation calls.

When the isolated GPU replay verifier is also enabled, its immutable submission
captures a value copy of the matching provenance receipts under the existing
capture budget. This is the join between actor/packet evidence and the isolated
reraster inputs. The replay still uses unchanged poses and original shader
commands. No live VRAM/cache resource is a replay destination.

The scene report's `gpu_commands` lists CPU-prepared raster-command bindings;
`queue_completion_proven=false` is intentional. No queue-completion, presented
pixel, complete-scene coverage or allocation-generation inference is made.

## Checks and remaining barriers

`pytest -q tests/test_scene_gpu_provenance.py` uses ASan/UBSan to check final
relocation, setup bounds, older-batch flush under another actor scope, immutable
copies, take-once behavior, duplicate shape/source/batch refusal, submission and
state-epoch mismatch, and unchanged input buffers. Source-wiring checks enforce
the actual append/flush/post-tile/relocation boundaries. The full GPU translation
unit is syntax-checked. These are controlled command-array fixtures, not a live
retail frame or an additional game build.

Real interpolation still needs consecutive owned frames with proven allocation
generations, complete camera/origin and background/slot0 coverage, stable resource
lifetimes and visibility/order policy. Matching equal pointers or coordinates is
not sufficient. Safe fallback remains original simulation cadence and raster.

## Queue completion gate

The opt-in isolated replay verifier now requires **Success**, not merely callback
arrival, from WebGPU's work-done callback before using the original endpoint.
The post worker is drained before registering that callback. Only the exact
captured submission IDs are marked `queue_completion_proven`; retired source
serials remain unmarked, and replay-owned receipt copies are refreshed by value.
A failed original completion refuses replay. Failed replay completion prevents
`MATCH`, even if later map/readback would otherwise succeed. Ordinary rendering
and simulation do not acquire a new wait; the existing diagnostic wait is used.

This means queue work finished, not that every command was valid, the image was
presented, or the scene is safe to interpolate. Allocation generation, complete
camera/background/slot-zero coverage and transform-to-raster reconstruction are
still missing. No intermediate gameplay frame is enabled. The targeted test
executes the production wait function with controlled callback statuses, checks
worker-drain/fence order, and verifies exact-submission and epoch refusal. This
is not a retail GPU or display acceptance test.


## Immutable motion diagnostic endpoint

With both existing diagnostic options enabled, the midpoint experiment
can reraster one qualified packed sprite. The two captured poses must land in
different render VBlanks: the GPU owner seals the earlier boundary after its
final flush and submit. Replay includes that boundary's complete compute
command prefix, so later foreground commands in the earlier frame still run
in their original order. The later pose proves continuity but its commands
are not replayed. No absent boundary or ambiguous match can authorize replay.

The original capture is read-only even during encoding and on exceptions:
the verified 28-word shape patch is uploaded only to its chosen private
submission. No guest update or drawing function is called. Changed source
epochs, registry write history, origin, view/model state, sprite material,
clipping, tile range, or a displacement above four GS pixels per axis refuse
the sample.

This still is not a frame sent to the window. An observed compute prefix is
not a proven complete scene/UI/presentation owner. Full camera semantics,
actor allocation-generation proof, external resource lifetime/visibility and
real game acceptance remain open; no switch or default changes here.


### Private comparison image

The optional PS2_GPU_MIDPOINT_OUTPUT diagnostic writes one exclusive P6 PPM
only after an unmodified baseline replay, a qualified midpoint replay and a
successful recheck of all live shader bindings. Left is the earlier original
pose; right is the sampled pose, both from the same captured compute prefix.
The image is a bounded CT32/CT24 framebuffer crop around the authenticated
sprite, decoded with the actual GS swizzle (one center sample per logical
pixel). It is **not a screenshot, presented game frame or complete scene**.

Use only a new .ppm file under the private user-data directory. No qualified
sprite, unsupported crop, an unchanged/fully obscured sample, reset, or an
existing destination leaves no newly published image. Artifacts contain game
pixels and should stay local. No file or extra baseline replay is requested
unless this output is explicitly selected.


### Opt-in window repeat

The replay harness may explicitly request PS2_GPU_MIDPOINT_PRESENT=1. A single
scheduled deadline may show one untracked midpoint only if the earlier source
was acknowledged and the immediately newer original source is retained but has
not yet been presented. The later source's acknowledgment token stays pending
and is handled at the next ordinary deadline. If it has already been shown or
superseded, the midpoint is refused rather than going backward.

Both sources must use the progressive compatibility buffer without window
sidecars, PC scene, second display circuit, overlay or screenshot request. The
earlier VBlank must finish with its exact display command and its unmodified
private replay scanout must equal the retained previous field word for word.
The sampled scanout must differ and leave all live GPU bindings unchanged.

The existing window blit uses the private replay scratch for that repeat.
There is no extra acquisition, gameplay tick, source acknowledgment or default
behavior change; a qualified sample delays the newer original by one existing
presentation deadline. Source replacement, reset, resize or stale receipts
refuse it. This experimental lane may decline all scenes and is not a claim
of Windows acceptance or general interpolation.
