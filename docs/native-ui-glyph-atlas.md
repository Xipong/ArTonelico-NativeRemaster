# Native PC-page GPU glyph atlas

The actual `System → PC settings` list now sends logical glyph quads instead
of allocating and painting a full-page RGBA bitmap on the EE-side producer.
`draw_native_list → Canvas → NativeUiRequest → gpu::draw_native_ui → native_ui`
is the connected production path. No guest glyph packet is decoded on this lane.
The existing font raster provider still supplies original 24×24 alpha4 tiles;
this change neither chooses a new font nor invents detail beyond those tiles.

## Ownership and rendering

`Canvas::glyph_mode` carries bounded white-ink quads and 0–128 opacity. Dense
caption canvases keep their existing RGBA representation. The renderer validates
all geometry/target constraints before changing its arena, queue or caches.
It builds an owned word stream with deduplicated 24×24 alpha4 glyphs and 16×16
logical-pixel tile lists. Quad positions are logical; density2 preserves the
previous PC-page 14px layout and equivalent 28px raster sampling.

WGSL computes maximum glyph coverage at each source texel, including overlapping
proportional bearings, then uses the existing density reduction/enlargement and
signed /128 blend. CT24 high bytes, CT32 alpha, scissor, queue ordering and cache
invalidation keep their original owners. Payload words are copied into the submit
arena before acknowledgment; no producer pointer or atlas state enters a save.
The atlas is per submission, not a persistent cache requiring reset handling.

Old explicit shader overrides without the glyph entry helper are refused before
any publication, so the original list remains the compatibility fallback. Unknown
targets, malformed commands or atlas-pack allocation refusal likewise retain the old draw.
Existing fatal allocation boundaries after `flush_all()` are unchanged; this is
not a promise to recover every allocator failure.
Zero opacity/empty lists are no-ops only after target and capability admission.

## Verification

- Actual PC producer fixture: 13 checks under ASan/UBSan, logical position and row
  geometry, glyph commands without CPU RGBA, flush/resume, sink rejection and fade.
- Actual submission-owner source slice: 582 checks under ASan/UBSan, owned atlas
  bytes, mode/count, no mutation on old-shader or geometry refusal, dense/stream
  regression coverage. Hardware/cache notifications are recording boundaries.
- Independent CPU decoder versus prior painter: 1,209,789 checks under ASan/UBSan;
  randomized glyphs, overlaps, all densities, opacity, duplicate atlas entries,
  540-command boundary and rejection preserving previous output.
- Full production WGSL offscreen readback: 1,080 cases, scales1–6, densities1/2/4,
  CT32/CT24, clipping, dense/sparse/glyph modes. Zero pixel differences or API
  errors. Incorrect glyph coverage, source addressing, reduction and stream index
  negative controls fail. Backend: Mesa llvmpipe OpenGL via Python wgpu0.33.0.

Leak detection was disabled for the ptrace executor; address/UB instrumentation
remained active. The controlled 156-glyph producer fixture encoded 8,148 bytes
instead of a 1,852,416-byte dense canvas; its synthetic repeated glyphs are not a
retail-font performance benchmark. No game FPS improvement is asserted. This is
not battle-font repair, Windows/full-runtime compilation, a game screenshot or
replacement of the remaining GS renderer. Those acceptance gates remain separate.
