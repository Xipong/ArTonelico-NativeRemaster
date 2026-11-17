# Nearest render-target sampling: evidence boundary

The primary renderer owns SCALE×SCALE samples per compatibility texel. Its
bilinear rendered-source lane reads those samples by source UV coordinates.
The ordinary nearest lane instead fetches a logical source texel using the
**destination** sample index `k`. At scale 1 those coincide. At larger scales,
non-1:1 mapping or fractional translation can select different inner samples.

`python tests/probe_native_rt_nearest.py` executes the production `sample` and
`tap_upscaled` helpers with a synthetic texture and compares both with independent
integer CPU coordinates. It intentionally uses a linear test address table, not
retail GS resources. The observed mismatch counts at scales 1..6 are
0/48/55/48/61/63 out of 64 probes. This is a sampler semantic witness, **not** a
full raster regression or proof that an actual game effect is wrong.

Sprites additionally have point snapping, edge clamps, and a narrow `rt_copy`
exception. Mip selection, rendered-page ownership, formats and intentional PS2
nearest effects also matter. Changing just the fetch call would be incomplete.
Default shader semantics and rendered-source admission remain unchanged. The
separate opt-in experiment below is deliberately narrower than the general case.

## Bounded live candidate trace

Set `PS2_GPU_RT_TRACE=FROM,TO` to inspect an explicit inclusive game-frame window
(for example `1200,1259`). Both values must be positive decimal integers, TO must
not precede FROM, and at most 600 frames are allowed. Invalid or absent values
are disabled. In the window, at most 4096 nearest textured primitives are checked
and at most 32 candidates are printed for the process. There is no allocation,
texture readback, image/text extraction or unbounded per-frame log.

A candidate means its read footprint overlaps previously rendered pages or the
pending batch target. Page-granularity overlap is conservative, not an assertion
that every sampled pixel is rendered. Records contain frame, scale, primitive,
format/address metadata, texture/destination rectangles, mip word and up to three
original vertices (including exact hexadecimal floating STQ). They do not contain
texture bytes, game strings or a screenshot. These details identify a bounded
case for a later complete raster fixture; the trace never changes draw flags,
shader sampling, target ownership or fallback.

An independent target-resolution framebuffer still requires separate geometry,
projection, resource, render-target and readback ownership. Neither this trace
nor presentation resampling provides that ABI.

## Opt-in exact CT32 sprite experiment

`PS2_NATIVE_RT_NEAREST=1` enables an experimental source-coordinate nearest lane.
It is **off by default**; `HAS_EXACT_RT=false` removes its shader branch from
normal pipelines. Old shader overrides without both the helper and specialization
constant retain the original route. No new projection or target framebuffer is
created by this option.

Admission requires the primary compute renderer, a nearest FST sprite, CT32
source and target, no mipmapping, no HD or hardware lane, an aligned source
whose entire conservative page range is already rendered, and a non-overlapping
source/target. Every exact source sample must remain inside the already tracked
texture-read rectangle and texture extent. Feedback, partial ownership, unknown
formats, range overflow and unsupported cases keep the complete original draw.

The host derives rational coefficients from original fixed16 XY/UV endpoints,
reduces them by GCD, and proves every shader i32 product and intermediate sum
fits. The shader evaluates source sample coordinates by integer floor division.
This avoids floating-point ties at odd scales without a global epsilon, guessed
offset or blanket nearest-filter change. Free sprite-record words carry owned
coefficients; original vertices, resource data and blend/depth behavior remain.

`python tests/run_native_rt_linux.py --work-dir /tmp/native-rt` runs the complete
production raster entrypoint, source sampler and frame writes with actual GS
swizzle tables and production host coefficients. A synthetic 2x zoom exercises
scales 1..6 and exact integer ties. The original route is a negative control;
CT24 source/target, bilinear and STQ defensive refusals must remain bit-identical.
The coefficient generator is also fuzzed under ASan/UBSan against independent
64-bit rational arithmetic, including overflow refusal and untouched output.

This proves the bounded synthetic raster case, not that a particular original
game effect intends this behavior. Keep the option off for ordinary gameplay
until trace/captured-game evidence identifies and visually validates a candidate.
