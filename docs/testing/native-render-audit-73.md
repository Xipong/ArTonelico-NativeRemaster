# Native render audit #73: verification and retail comparison

The component tests exercise real Vulkan/WGPU pixels, CPU state layout, and the CPU presentation protocol. They do not reproduce Viola Forest, a real battle transition, or Windows display pacing.

## What changed

- **Machine state:** Save format v13 records the two CLUT load comparators along with the latched palette. When older compatible files lack comparator evidence, keep their palette; the first relevant CLD4/5 operation loads and establishes the corresponding comparator. Rewind and F8 rollback start a new host input/presentation generation, leaving authenticated pointer boot binding intact. An ACK for the same guest frame from an earlier generation cannot acquire ownership. Native text / widened source logic still reject unsupported full savestates.
- **Present:** Menu geometry clears its hit tests on an unavailable drawable. Optional overlay GPU allocation either publishes the whole valid resource tuple or rolls back; the same request can be retried. Retained presentation separates idle/deferred/pending/completed/rejected and only acknowledges the overlay generation actually shown. The non-scheduled quick-menu redraw also checks that receipt before retrying. The main menu and non-ASCII notices reuse the configured Cyrillic font and UTF-8 scalar layout; the compact menu still fits smaller drawables.
- **Draw:** One render pass can cover consecutive compatible draws with the same command boundary, target and written planes, no intervening clear/copy/import, and no non-frozen dependency on a plane written by an earlier draw. All bindings are retained before opening the pass. A separate authored-engine test covers Clear → Load. Fixed-function blend applies only to exact integral byte operations with supported masks and depth behavior. Other materials still compose using ordered, conservatively bounded snapshots (including exact Z where required).
- **Resource preparation:** Includes the ordered-transfer and direct decode work from #72, with parameter pages retaining unsubmitted ranges across rollover, shared immutable metadata, indexed LRU entries and batched alias overlays. TIM2 candidates and text glyph/row lookups retain exact matching rules.
- **Cleanup:** One SHA-256 implementation with mirrored build includes; portable explicit diagnostic inputs; removed only the unreferenced tile-list implementation and its tests. The audio replacement's rollback copies, zero-timeout wait behavior, and quick-menu CPU glyph blending remain unchanged. Measure them independently before optimizing them. The clipped scene snapshot clear remains necessary.

## Reproduce a retail baseline and candidate

1. Use the same authentic assets, autosave/checkpoint and input route on the same Windows machine. Compare the PR parent and candidate from a repeatable field route, 3D battle/exit and a HUD/menu route. Check at least 4:3, 16:9 QHD, and a 16:10 window with the normal fitted view, on DX12 and Vulkan. Test non-interpolated frames before checking the normal player's interpolation. Do not overwrite the live save/card.
2. First capture without instrumentation for wall/source pacing. Compare CPU/source timing with `tools/compare_frame_timing.py`, native application presents separately, and display pacing using a PresentMon capture. Obtain GPU execution time from a graphics capture of the same route; neither submission time nor source ACKs are GPU time or physical scanout. Report median/P95/P99 and worst sustained intervals rather than mean FPS alone.
3. Repeat with `AT1_RENDER_TAIL_TRACE=FIRST:LAST` (up to 256 source frames). Record the counts and bytes from `scene-source-copy`, `scene-destination-copy` and `scene-exact-z-copy`; `scene-render-passes` fields are pass and draw-op count; `scene-bind-groups` and `scene-texture-import` fields are creates (misses) and hits. `scene-pipeline-miss` gives exact PSO key in field `a`, success in `b`; `scene-pipeline-validation` has the same key and blocking poll count. Compare timestamps as durations on the same process clock. Use shader/GPU profiling for total pass/dispatch and resource allocation counts; these tail counters cover the named scene phases, not all WebGPU activity.
4. To separate a measured PSO cold miss from ongoing work, extract successful keys from a trace and pass them as a comma-separated list (decimal or hexadecimal) in `AT1_RENDER_WARM_KEYS` on the next launch. It is optional, bounded to 32 entries and applied at startup; keep an ordinary cold and warmed trace, and do not claim the warm trace is a cold-start improvement.
5. For a remaining one-frame hole, inspect adjacent original frames; first find the same object in the source writer, then compare attachment bank/generation, material and CLUT, native admission, encoded draw and displayed frame. A matching offscreen fixture is not proof that any particular retail object reaches the writer.

## Current controlled results

| Control | Before | Candidate |
| --- | ---: | ---: |
| 32 compatible draws, same attachment | 32 render passes | 1 |
| 8 compatible draws, alternating textures | 8 render passes | 1 |
| Six direct packed texture imports | 12 passes / 12 dispatches / 24 buffers | 6 passes / 6 dispatches / 9 buffers |
| Four ordered packed-memory transfer dispatches | 4 dispatches | 4 dispatches in 1 compute pass |

The workloads validate pixel order and color/depth/palette values independently. These are component counts, not a measured retail FPS gain. WGPU software Vulkan cannot stand in for Windows DX12, production GPU timing or the reported retail flicker.

## Follow-up: diagnosing the render tail after the drawable-aspect change

Keep the ordinary A/B run free of diagnostic logging. If the runs stop at different points, compare only the common source range and keep skipped source IDs in the ACK gaps. Use a bounded `AT1_RENDER_TAIL_TRACE` replay around those source IDs, on both revisions, at the same resolution and render density. For a density comparison, 100% and 125% need the same fixed route and window size. A scaling difference alone does not identify which GPU stage stalled.

| Event | Field a | Field b |
| --- | --- | --- |
| `scene-fork-copy` | Copies made to preserve leased scene color | Bytes copied |
| `scene-masked-import-copy` | Ordered partial import plane copies | Bytes copied |
| `scene-masked-import-z` | Partial hardware depth refreshes | Total scissored pixels before per-word masking |
| `scene-alias-reclaim` | Retained native alias bytes at the 192 MiB boundary | Dirty planes before reclamation (zero means no GPU export) |
| `native-scene-prefix` | One-based prefix ordinal for this encode | Indexed submissions in flight before the prefix |
| `native-scene-encoder-count` | Physical prefixes plus the final encoder for this source job | Whether the final encoder is handed to the worker |

The prefix span can contain `finish`, `queue`, and `oldest-fence` spans; do not add nested spans as if they were independent GPU time. The in-flight limit and capture credit are unchanged. A dirty eviction still exports in producer order; a clean eviction does not force an encoder split. Decoded resources remain keyed by native overlay revisions and the packed page/mip/CLUT data they actually read. Whole-cache invalidation is retained for resets and unclassified packed writes. Do not treat an alias-limit crossing or a cache miss as a measured gameplay stall without a paired timing trace.

For a same-executable test of physical encoder cuts in a dense native-draw/CLUT source, set `AT1_GPU_FRONTIER_TRACE=8503:8505`, leaving `AT1_RENDER_TAIL_TRACE` unset. Compare the stock path with `AT1_SCENE_ENCODER_COALESCE_QA=1`: the trial retains each logical scene cut but keeps at most two adjacent logical epochs in one encoder. It is confined to asynchronous, non-mip native-draw/CLUT work without capture, readback or other transfers. Compare `prefixes`, `coalesced_cuts`, and **both** `prefix_finish_ns` and the final `finish_ns` in `[at1-gpu-frontier-post]`, joined by frame and serial. A finish moved to the worker is not a finish saved. Keep the old physical bound as default unless an untraced target-device A/B improves source cadence without worse latency, allocation pressure or validation failures.
