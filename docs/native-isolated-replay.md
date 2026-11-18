# Isolated GS command replay foundation

Status: **experimental diagnostic, not working animation interpolation**.
Default game presentation and simulation are unchanged. No player-facing option
is enabled. An opt-in one-frame verifier is connected to the production command
capture boundary; it does not present its replay output.

`runtime/src/gs/gpu/isolated_replay.hpp` reruns owned compute submissions against
private copies of all six persistent GS shader resources: VRAM, swizzle tables,
CLUT, scratch, upload cache and decoded texture cache. Parameter and arena buffers
are recreated from owned submission data. Live resources are only copy sources
at initialization and are not retained by the helper. Every replay resets all
six private buffers to the immutable initial snapshot.

Upload-cache versions are part of each submission. Transfers are ordered inside
the command encoder before the matching draw. Queue writes to a shared cache
would incorrectly expose the last version to earlier submissions. The helper
uses independent upload buffers instead. Capture limits reject oversized or
invalid command streams before submission. It does not call EE, VU, gameplay,
audio, input, or a presentation callback.

## Evidence

Run from a full checkout with a C++20 compiler, Linux Python `wgpu` (tested 0.33.0)
and a working OpenGL/Vulkan adapter:

```
python tests/run_isolated_replay_linux.py --work-dir out/replay --backend opengl
```

The offscreen test uses a probe touching all mutable bindings and reading all
read-only bindings, two different cache versions, poisoned original resources,
repeated execution and invalid-input refusal. It also runs the complete
production `gs.wgsl` native UI entry point against private VRAM and checks its
pixel plus unchanged live VRAM. Tested on Mesa llvmpipe/OpenGL. The runner records
source hashes, adapter output and pass/fail in `isolated-replay.json`.

## Production diagnostic boundary

For developers invoking the native runtime directly, set
`PS2_GPU_REPLAY_VERIFY=120` to capture one source frame ending at the selected
vblank. The normal launcher intentionally does not expose this as a game setting.
The diagnostic pauses to read back and compare all six final private resources
against the real frame's final state, then checks that the real resources stayed
unchanged. `MATCH` means fixed-command resource parity for that captured frame,
not new animation or complete camera semantics. `NOT VERIFIED` is not acceptance.

It refuses simultaneous legacy benchmarking, non-primary renderer, HW/HD/profile
side channels, more than 1024 submissions, 64 MiB command capture, a 512 MiB
snapshot/work allocation budget, state loading, changed device/resource identity,
scale, resource sizes or unsupported backend changes. CPU allocation failures
retire the diagnostic. All fallback cases leave the original presentation path
in charge. This diagnostic can stall and consume substantial memory; it is not a
performance option. Capture/replay remains render-owner-only, with the normal
asynchronous submit path disabled by the existing benchmark boundary.

The full translation unit passes a Linux C++20 syntax check. Runtime integration
has not been executed against a real game frame, so its first live result must be
reviewed as new evidence rather than presumed parity.

## Not yet proven

This is not full-game scene capture or higher-Hz motion. Current production
benchmark code replays into shared resources and must not be repurposed for
interpolated presentation. The isolated verifier adds bounded capture and fail-closed lifecycle guards,
but still requires real-game parity evidence before use beyond diagnostics.
The existing actor observer does not establish complete camera, background or
slot-0 draw coverage, stable object generations, or interpolation semantics.
Repeating these commands would redraw the same poses, not create animation.

Full game assets were not present in this test environment. No Windows gameplay,
real scene parity, QHD/4K motion or audio synchronization acceptance is claimed.

## Owned geometric replay operation

`sprite_translation.hpp` adds a restricted translation of an already-owned
sprite raster record. It accepts only a successfully completed receipt for the
same submission and current capture epoch, and matches the complete captured
shape, setup and parameters against the owned command data. It changes only
XY and the clipped bounding box. Other attributes, source data, resources and
command order are unchanged; no guest code is called. It rejects nonfinite or
out-of-range geometry, non-sprites, stale receipts and translations that cross
conservative tile-list boundaries. Re-binning and object identity matching are
not implemented. Rejection is atomic: no words of the input change.

The offscreen test now invokes the unchanged production `raster` shader on
source, end and geometric midpoint copies of a synthetic solid sprite. Each
frame has the exact expected rectangle; the midpoint differs from both endpoints,
and live VRAM remains unchanged. The CPU sanitizer test covers 38 acceptance and
refusal cases, including stale epochs, wrong submission, changed parameters,
nonfinite offsets, invalid indices and repeated use of an already-modified copy.
The test runner records the translation helper and provenance header hashes too.

This operation is not called from game presentation. It is an executable
building block, not a claim that object lifetime, camera continuity or actual
game-frame interpolation has been proven. A scene matcher must establish those
facts before requesting any such intermediate; absent proof the original frame
remains authoritative. The current witness is scale 1 on Mesa llvmpipe, not a
Windows/Steam Deck performance or full-game acceptance test.

### Capture-bound motion proposal (not presentation)

`sprite_motion_candidate.hpp` connects two owned `at1_scene_capture::Frame`
values and their completed GPU receipts to `translate_sprite`, instead of
accepting an arbitrary displacement. Transactions and source frames must be
adjacent. Each receipt must bind uniquely to its capture's actor/component/packet
offset, have a current provenance serial, and represent an ordered completed
submission. Missing, duplicate, overflowed or rejected capture data is refused.
The source-bound origin must be unchanged both within and between captures;
local sprite geometry, sampled transform, GPU material state, size, depth, color
and texture coordinates must match. Only screen XY changes are proposed.

The consumer owns values and does not access guest memory, advance simulation,
call draw functions, or change presentation. `replay_sprite_candidate` applies
that proposal only to an owned replay submission, using the existing atomic
bounds/tile/resource validation. The CPU test now instantiates the **real capture
Frame type**, verifies a midpoint write and 20 capture/receipt rejection cases,
in addition to the 38 owned-translation cases (ASan/UBSan).

Crucially `SpriteMotionCandidate::presentation_safe` remains false. Same actor
address/component and matching sampled transform do not establish actor lifetime
(no destroy/recreate between frames) or the entire camera. This is a diagnostic
join ready for captured evidence, not an enabled gameplay interpolation mode.
The game keeps its original raster fallback. Production use still needs
source-bound generation and complete camera continuity, plus gameplay captures
covering scene transitions and resource changes.

### Registry write continuity

The source lifecycle in `unit_002B` identifies reset (`0x1aed48`), slot-zero
registration (`0x1aee1c`), slots1–29 registration (`0x1aee28`), removal
(`0x1aee6c`, cleanup calls then slot clear), and allocation (`0x1aeedc`,
432 bytes through `0x100388`, slot store then `0x1b3fdc` initialization).
These paths write the 30-entry table at `0xd11e20` through EE stores.

An opt-in revision barrier now tracks **writes**, not just pointer differences,
to each registry slot. A zero then the same old pointer cannot disappear between
two sampled frames. Byte/halfword/vector writes and overlapping slot writes are
covered, including EE aliases. Native memset/LZR/resource uploads and DMA target
writes also notify this barrier. Counters fail closed on overflow. Capture owns
each slot's epoch/revision, rejects writes during drawing, and the motion proposal
requires nonzero equal revisions across captures. No guest logic is changed.

This proves continuity of observed registry membership, **not arbitrary heap
allocation lifetime**: direct host writes outside instrumented paths, in-place
actor reconstruction and full camera semantics still need source evidence.
Presentation remains disabled. The test exercises remove/reinsert, same-value
writes, aliases, straddles, outside bounds, enable/reset epochs, plus rejection
of changed/absent capture revisions. Camera origin and transform remain bounded
samples, not a claim of complete recovered camera identity.

### Per-sprite projection inputs

The capture now owns the two 4x4 matrices at render-context offsets80 and144,
the three basis vectors at336..383, and the projected origin at384..399, sampled
at the same bound sprite packet endpoint as its combined matrix. These are not
frame-wide guesses: `0x1b50f0` multiplies the position through the matrix at80 and
writes384, then multiplies the matrix at144 by the four vectors at336..399 into
the combined matrix at208. The sprite route (`0x127abc`) can further scale that
combined matrix; the existing snapshot retains the actual resulting matrix.

A translation proposal now requires identical per-sprite matrices/basis and
projected depth/W, in addition to unchanged origin, local vertices, resulting
combined matrix and GS setup. Only projected XY is allowed to differ. This
closes the previous hole where different view inputs could be hidden behind an
equal resulting transform. The matrices are source-bound projection inputs for
this sprite arm, not a complete camera model for backgrounds, other draw arms
or a scene-cut classifier. The report exposes the owned bytes for gameplay
validation. No player-facing two-frame render queue or presentation switch is enabled.

### Presentation integration stop boundary

Do not connect a midpoint to `present_again()` yet. The bounded `latest_pair()`
now owns two adjacent draw transactions, whereas one GPU frame may contain
several. The opt-in verifier can retain two capture boundaries and run an owned
midpoint prefix, but still does not own all source transactions for a scene. Presentation
reads live scratch through `g_blit_group`; display commands alternate retained
field regions. The async post path also owns surface handles and acknowledgement
tokens. Replacing the live scratch or issuing an independent surface present
would violate these ownership contracts even if the sprite transform is valid.

Resumption requires a bounded transaction/submission history, two owned resource
states within a shared memory budget, an owned-scratch presentation binding and
integration with field history, async completion, resize/device-loss resets and
exactly-once acknowledgements. Then use a real game trace for scene changes and
camera/resource lifetime acceptance. Until then the original presentation is the
only enabled path. Further isolated diagnostics are not a substitute for this
integration or a working high-refresh game mode.

### Runtime-owned two-endpoint diagnostic

For a direct runtime diagnostic run, set both `PS2_GPU_REPLAY_VERIFY=<vblank>`
and `PS2_SCENE_CAPTURE=<new-report.json>`. The verifier captures the selected
boundary and the next one. Without scene capture, the original one-boundary
verifier is unchanged. The public launcher's `--scene-capture` alone does not
enable the midpoint probe: the launcher strips inherited `PS2_*` overrides.
The EE producer retains two value-owned transactions;
the verifier snapshots them before blocking on the actual queue fence. It joins
receipts by their captured source frame and transaction, never by the diagnostic
vblank counter or a guest pointer. Captured scratch epochs, provenance serial
floors and per-actor registry revisions refuse lifecycle discontinuities.

Only after the ordinary fixed-command replay matches and live bindings remain
unchanged does the production consumer try a nonzero half-way sprite proposal.
It runs at most one accepted earlier-submission prefix through the existing
private replay resources and production raster pipelines. The altered shape
words are restored on success, refusal and exception; all live shader bindings
are read back again afterwards. A bounded 256 receipt-pair search and existing
capture/allocation limits remain in effect. Diagnostics say `presentation-disabled`
and `no display authorization`, not that gameplay interpolation is enabled.

`tests/test_runtime_scene_motion.py` executes the extracted production consumer
with the real candidate and translation helpers: midpoint words, earlier-only
prefix, receipt completion, source mismatch, bounded refusal and exception/fence
restoration are checked under ASan/UBSan. The extended sprite test also checks
immutable pair retention, skipped transactions/ticks, epoch changes, serial
invalidation, configure reset and 30 capture-bound refusals, in addition to 38
translation cases. Production GPU syntax and the existing real-shader isolated
midpoint/immutability regression were separately checked (OpenGL llvmpipe).
This is not a captured live-game midpoint witness. Vulkan execution was not
confirmed in this environment.

Limits: the two latest transactions can be outrun by a faster EE producer, and
receipts are bounded; both cases refuse rather than guess. The snapshot covers
one packed sprite arm, not full actor/background/camera ownership. A prefix is
not a complete interpolated frame. Source frame numbers establish consecutive
observations, not a recovered wall-clock animation schedule. No extra presented
frame, actor extrapolation, FMV modification, simulation tick, audio/input change
or high-refresh activation is introduced. Live trace evidence, full scene order,
resource/camera continuity and owned presentation integration remain required.
