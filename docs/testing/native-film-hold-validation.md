# Native film seals and bank holds

`tests/test_native_film_holds_wgpu.py` is an asset-free integration gate for
native source retention. It reuses the existing whole-frame fixture build
and independent native pixel oracle. Inputs are deterministic, non-neutral
YUV plus descriptors satisfying the checked-in record-35 contract. They
are not a retail movie, ELF/AOT witness or proof of game playback.

The executable uses real production capture/replay, GS ordering,
`seal_pc_scene`, source-bank selection and the final blit. Non-film native
sources and their holds must take the retained-texture route; the fixture
asserts `texture_scene` at every selected, held and refused scanout. Film
composition continues to use its packed native source.

The targeted gate verifies:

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

A broader check of the initial headless canonical whole-image path found
black/background output where the legacy strip path drew the synthetic
image. This discrepancy reproduced with the exact original fixture and
source from main `1d14e52005ab5dca01cbc75725ea3b28665548a6`: all 28 RGBA
files were byte-identical between main and this branch on the same input
and driver. It is therefore not introduced by the retained-texture change,
but its underlying cause remains unresolved. This targeted gate does not
claim that canonical comparison or the full retail whole-frame suite
passed. Retail movie, trace and artwork validation still requires their
authenticated private inputs.
