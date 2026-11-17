# Optional lossless DDS texture replacements

The replacement consumer and HD shader support explicit RGBA8 and BGRA8 UNORM
alongside existing BC1/BC2/BC3. This makes user-provided lossless texture art
possible without BC block compression. It does not recreate missing detail in
original assets, change the original art by default, or certify a third-party
HD pack as an accurate reference.

Accepted lossless formats:
- DX10 `R8G8B8A8_UNORM` (28) and `B8G8R8A8_UNORM` (87).
- Legacy 32-bit `RGB | ALPHAPIXELS`, with exact eight-bit R/G/B/A masks in
  RGBA or BGRA order. No inferred alpha or ambiguous channel masks.
- Tight rows only: `DDSD_PITCH`, pitch exactly width * 4, no `DDSD_LINEARSIZE`.
- Single 2D image, dimensions at most 8192 each. The declared mip chain must
  exactly match the file envelope; the renderer consumes only its base level.

sRGB, typeless, premultiplied, alpha-less XRGB, array/cube/volume textures,
padded rows and malformed/truncated payloads remain rejected. Raw alpha is
preserved, not converted from 255 to the PS2 value 128. BGRA swaps only R/B.
Existing wrapping, region offsets and nearest/bilinear sampling stay shared.

Memory limits are unchanged: the live loader rejects files over 128 MiB and
checks its configured cache budget (default 64 MiB) before allocating/reading
base pixels. The GPU submit arena remains bounded by its existing 32 MiB/device
limits. A valid DDS can exceed these budgets and fall back to original GS
rendering; lossless textures are not an automatic performance improvement.
The in-memory parser is independently dimension-bounded (maximum 256 MiB base).

The `cdea0da` baseline had these formats in the runtime parser/shader but not in
the canonical `native/` authoring copies. Restaging could therefore remove the
runtime's RGBA/BGRA support. The canonical parser, format declarations and shader
snippet now match that already-used runtime. No cache, identity, payload or
sampling policy changed in this synchronization. The regression verifies exact
parser/header mirrors and inclusion of the canonical shader in production WGSL.

`tests/test_lossless_dds.py` exercises CPU decode, RGBA/BGRA parity, exact mip
length, pitch and unsupported-format rejection, and unchanged BC acceptance.
It does not establish live scene appearance, GPU correctness or Steam Deck FPS.

Optional `tests/check_lossless_dds_wgpu.py` appends a small test entrypoint to
otherwise complete production WGSL and checks actual RGBA/BGRA nearest, clamp
and bilinear readback. It passed on offscreen Mesa llvmpipe OpenGL, not a physical
Steam Deck/GPU. Existing native-UI offscreen regression also passed 180 cases
at scale 1 with this complete shader. Vulkan was unavailable in this workspace.

Format references: [Microsoft DDS guide](https://learn.microsoft.com/en-us/windows/win32/direct3ddds/dx-graphics-dds-pguide),
[DXGI format enumeration](https://learn.microsoft.com/en-us/windows/win32/api/dxgiformat/ne-dxgiformat-dxgi_format).
Strict pitch admission is intentionally narrower than DDS writers that emit
unreliable pitch fields; those files fall back instead of being guessed.
