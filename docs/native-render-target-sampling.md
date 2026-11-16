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
No shader semantics or rendered-source admission are changed by this checkpoint.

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
