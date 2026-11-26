# Native film seals and bank holds

`tests/test_native_film_holds_wgpu.py` checks both canonical film output and
native source retention. It reuses the whole-frame fixture build and independent
native pixel oracle. Inputs are deterministic, non-neutral YUV plus descriptors
satisfying the checked-in record-35 contract. They are not a retail movie,
ELF/AOT witness or proof of game playback.

The executable uses real production capture/replay, GS ordering,
`seal_pc_scene`, source-bank selection and the final blit. Non-film native
sources and their holds must take the retained-texture route; the fixture
asserts `texture_scene` at every selected, held and refused scanout. Film
composition continues to use its packed native source.

The targeted gate verifies:

- Byte-for-byte RGBA parity of the ordered whole-image draw and the original
  point-sampled strips, in canonical scanout and after the packed 4:3 blit.
- All eight native pixel outputs at 100% and 125%, with point and linear
  sampling, both movie banks and holds of the previous bank.
- Exact retained wide RGBA across repeated movie-entry sources, until the
  selected bank actually flips.
- Exact classic RGBA holds across unrelated writes after the mutable
  working attachment has been invalidated.
- Revocation on missing movie proof/stamp, noncontiguous source tokens,
  changed layout or render scale, and overlapping RGB or Z writes.
- The final 4:3 viewport, opaque alpha, black bars and pixel resolve.

Run it with a pinned Linux WGPU SDK and Vulkan ICD:

```sh
AT1_LINUX_WGPU_ROOT=/path/to/wgpu-sdk CXX=clang++ \
  python -m pytest -q tests/test_native_film_holds_wgpu.py
```

The native GPU CI job runs the same gate. The fixture uses NumPy; the
Pillow dependency is loaded only by the separate retail comparison-sheet
generator.

## Local result and scope

LLVM 19, WGPU Native 29.0.1.1 and Mesa llvmpipe passed the production hold
assertions and all eight native pixel oracles. Point target error was zero,
linear target error was at most one RGB level, and final resolve error was
zero. The existing atomic portrait and indexed-cell Vulkan fixtures also
passed, including ordered wide/classic bank handoff and original 4:3 RGBA.

The original canonical whole-image path drew black over a clear, or left
the background unchanged when blending. The owned RGBA8 sampler and a
direct CLUT reader used the same setup bit, so native draw bytes were looked
up as palette indexes from canonical VRAM. The owned-image lattice now has
its own bit; the CLUT reader and the separate native film seal are unchanged.

An authenticated replay of retail `AT_OP01.SFD` (decoded frame 84) on
Vulkan llvmpipe matched the original strips in all RGBA pixels, for both
point sampling and the tinted/blended control, before and after the final
blit. The 320×224 retail `OP_roll1.SFD` (decoded frame 84) also matched
the original strips and the independent 2× point-upscale oracle. These
replays cover canonical publication and its consumer, not the whole retail
FMV suite or live gameplay.
