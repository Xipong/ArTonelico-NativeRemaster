# Native film seals and bank holds

`tests/rendering/presentation/test_native_film_holds_wgpu.py` checks both canonical film output and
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
  python -m pytest -q tests/rendering/presentation/test_native_film_holds_wgpu.py
```

The native GPU CI job runs the same gate. The fixture uses NumPy; the
Pillow dependency is loaded only by the separate retail comparison-sheet
generator.

## Retail and gameplay boundary

The separate retail film fixture compares decoded `AT_OP01.SFD` and the
320×224 `OP_roll1.SFD` with original strips and an independent point-upscale
oracle, including tinted/blended input and the final blit. See
`tests/run_fmv_whole_frame_wgpu.py --help` for its private input requirements. These
fixtures do not establish complete retail FMV coverage or live Windows
playback. Validate movie entry, bank holds, visible subtitles and continued
gameplay in the ordinary PLAYER before release.
