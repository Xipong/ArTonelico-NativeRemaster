# Native UI fractional render scales

The native UI compute lane now integrates exact source-texel coverage for both
reduction and fractional enlargement. A density-4 caption at GPU scale 5 or 6
previously used nearest sampling: individual stem samples acquired unequal
widths, creating staircase edges. Density 2 at scale 3 had the same problem.

Coverage uses integer rectangle intersections and premultiplied color, followed
by one conversion back to straight RGB for the existing GS alpha-128 blend.
Hidden RGB in transparent pixels cannot create colored fringes. An exact integer
multiple of the source density retains the original fast path, including every
density-1 canvas. This is not a global texture filter: original PS2 artwork,
caption geometry, font metrics, outlines, scissor, CT24 preservation and source
packet retirement are unchanged. Each sample remains inside its logical pixel;
compact pixel-stream records therefore need no neighbor lookup or halo.

Validation: `tests/run_native_ui_linux.py --red-control` covers the production
shader at scales 1 through 6, dense/sparse/glyph inputs, alpha and CT32/CT24.
Its independent lattice oracle also catches the old nearest path at scales 5/6.
The captured retail producer/DMA caption mode covers 52 actual caption canvases
through this same production shader. These are offscreen readback tests, not a
claim of full game or Windows visual acceptance.
