# TIM1 upload and sampling through the production CPU GS

This isolated test feeds the five authenticated private B01 atlases through the
owned TIM1 preparation and transfer helpers, the **actual GIF walker**, and the
production `gs.cpp` image upload/addressing implementation. It then samples them
with the actual `raster.cpp`. No game data is committed or required for the public
source checkout. Set the same private input variables as documented in
`native-tim1-palette.md`; without them the test skips.

The native stream is not hand-decoded by a replacement test implementation.
The walker body is extracted from the checked-out production `gif.cpp`. Its sink
calls production packed-register and image handlers. The test compiles production
GS and raster code with PS2_GPU absent; the optional external backend is disabled.
Queue state is explicitly synchronous. Scheduler, interrupt and VU trace calls
throw if unexpectedly reached. These boundaries do not replace GIF decode,
transfer state, pixel addressing, CLUT loading or rasterization.

For every atlas the fixture checks:

- image plus palette upload in 1-, 7- and 4096-qword chunks, with a completed GIF
  path at the end;
- all 65536 indexed texels and all 256 permuted 16-bit CLUT entries via production
  VRAM reads;
- untouched sentinel bytes outside the image's 64 KiB and the palette's reserved
  8 KiB page, within the fixed 4 MiB GS memory;
- a 256×256 textured sprite into a nonoverlapping 32-bit framebuffer. Every output
  pixel matches an independent RGB555/STP conversion of the original file palette.

## Explicit limits

The last step uses **test-only** TEXA with TA0=TA1=128 and AEM=1, nearest sampling,
PSMT8/PSMCT16, decal colour, no depth/alpha tests or blending, and a 1:1 sprite. It
checks the sampler under those conditions, not the game's live TEXA policy or a
recovered original scene. Alpha is zero for zero RGB with STP clear, otherwise
128; RGB channels are expanded by shifting five-bit values left by three, matching
this GS domain, not by a separate sRGB/255 conversion.

Image base block 0, palette base block 512, and framebuffer base page 32 are fixed,
nonoverlapping test allocations. No general VRAM allocator, resource retirement,
render-thread queue or present/ACK ownership is established. Output remains in
memory and is neither saved nor published. This is CPU acceptance under
ASan/UBSan, **not GPU or live gameplay acceptance**, and it does not alter source
animation timing or enable interpolation in the game.
