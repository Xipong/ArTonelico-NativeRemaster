# Shop preview UI and its object camera

This checkpoint aligns the Shop mode-5 preview's icons and numeric fields
with its already transformed frame, separators and text. It does not enable
widescreen Shop mouse input or alter the item's object geometry.

Original JP source `2dbaf0` constructs preview P=Shop+70768 and calls `31d804`
with mode5, selecting `41d8d0`. This is 19 descriptors plus a zero sentinel:
one frame, six separators, eight icons, two text records and two right-aligned
numbers. The source scope validates all types/resources, frame196×174,
preview mode/template/visibility, synchronized buy/sell owner phases and the
original `116588→1163b0→31dbc4→2dbba8` return chain. Other users of these
shared atlases are not newly admitted. The complete UI descriptor family is
covered, rather than moving only an icon or numeric field.

## Separate object rendering, no double transform

The preview owns four608-byte Grathnode objects at P+112. Their original
constructor table (`8bc048`) supplies resource names, group4 and **type1**.
`32036c` places their XYZ from the UI position; `320434` applies the original
scale animation and calls `1505e8→14fe1c`.

Important scope correction: the `14fe1c→12c888→12c8b8→342450` camera call
belongs to the **type5** branch, not the initialized type1 Grathnodes. Their
constructor does initialize the same shared camera through
`3202dc→12b128→12c8b8→342450`, but the type1 per-draw continuation proceeds
through `1500b8/1511f0`. Its final active matrix, geometry and clipping have not
yet been certified by the isolated camera test. Do not infer full preview
render or occlusion proof from that numerical result.

The tested shared camera's horizontal matrix scale is multiplied by0.75
around GS centre2048, equivalent to UI logical centre320
(`x'=80+0.75*x`). This is a matrix property, not proof that every type1 draw uses
that matrix. The checkpoint leaves object position, animation, geometry,
camera, clipping and raster pipeline untouched. No additional transform is
applied to those objects while their exact path remains under investigation.

## Checks and limits

- `test_shop_preview_panels.py`: pinned original packet producers for all15
  decorations; all XYZ X endpoints exactly once, UV/color/Z/header bytes
  unchanged; both buy/sell, wrong caller/mode, inactive/movie fallback. Existing
  cached/fallback text paths are also exercised with controlled text data.
- `test_shop_preview_numbers.py`: both original type20 descriptor producers,
  values0,1,12,99,1234; alignment and complete glyph packets; source scope and
  schema/sentinel negatives.
- `test_shop_preview_projection.py`: shared camera setup, identity and VU
  matrix multiplication, with the production wide hook. Twelve representative
  camera configurations preserve15 of16 matrix words and change only horizontal
  scale; sample projected coordinates satisfy the same centre affine. Inputs
  are controlled, not captured live gameplay camera state. This fixture does
  not execute the type1 object activation or draw continuation.

These are source-backed isolated CPU checks, not a full Shop frame replay,
live screenshot, independent HD framebuffer, or a GPU/Deck performance result.
No original assets or generated game source are included. Original art and
existing object rendering remain the reference; wide mouse remains disabled
pending its own completed geometry and presentation acknowledgment.
