# Source-bound widescreen PC glyph atlas

The authenticated System PC child now uses the same horizontal mapping as its
original glyph packets: `x' = 80 + 3*x/4`. This does not alter Hor+, camera/FOV,
other UI labels, or the source page layout. Source anchors, glyph advances and
14px row geometry remain unchanged. The enclosing destination interval rounds
outwards once; individual glyph positions and widths are never rounded to a
new grid independently.

The new atlas transport mode performs inverse area integration over the existing
dense source glyph grid. A destination sample owns its write, including fractional
edge coverage, without splat collisions. Coverage may cross logical pixel/tile
boundaries. Source space clips the atlas; destination space applies GS scissor.
CT24 masking and source-over remain the existing production implementation.
This retains the existing density-2 font sampling, not unlimited font resolution.

The producer sets the transform only after authenticating the original child
list. Target admission, dispatch bounds, dirty pages and cache invalidation all
use its transformed bounds. Explicit old shader overrides lacking the affine
entry helper refuse before renderer mutation; the complete original glyph list
remains the fallback. Ordinary 4:3 pages retain the existing atlas mode.

## Witnesses

`python tests/run_native_ui_linux.py --affine --red-control --work-dir /tmp/ui-wide`
runs the complete production shader with an independent integer unit-cell oracle:
scales 1..6, densities 1/2/4, all four fractional origin phases, overlapping and
shared atlas glyphs, opacity edges, CT24/32, and scissor. A deliberately shifted
anchor is the negative control. The ordinary invocation also checks unchanged
non-affine modes. `test_native_ui.py` covers actual producer and submission-owner
boundaries, fallback, retained source anchors and owned stream lifetime.

These are offscreen/readback and source-bound fixture proofs. They do not certify
a live full-game menu, the original seventh root entry, all dialogue packs, or an
independent target-resolution scene framebuffer.
