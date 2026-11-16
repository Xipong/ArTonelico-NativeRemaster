# VRAM coherence differential regression

## What was taken from Grandia, and what was not

Reviewed Grandia III: Open Skies at
[`0620fd911f4966a79f52cf3ac683b678b10e90ff`](https://github.com/GranasSabre/Grandia3-OpenSkies/tree/0620fd911f4966a79f52cf3ac683b678b10e90ff), specifically
[`runtime/src/gs/gs_gpu.cpp`](https://github.com/GranasSabre/Grandia3-OpenSkies/blob/0620fd911f4966a79f52cf3ac683b678b10e90ff/runtime/src/gs/gs_gpu.cpp)
and [`docs/ANDROID_VULKAN_RENDERER.md`](https://github.com/GranasSabre/Grandia3-OpenSkies/blob/0620fd911f4966a79f52cf3ac683b678b10e90ff/docs/ANDROID_VULKAN_RENDERER.md).

Grandia tracks an owner, CPU-shadow freshness and a write stamp for each of the
16,384 physical 256-byte blocks. Its 512 page stamps accelerate validation.
A partially overwritten GPU-owned block must first recover the untouched bits.
D3D surfaces, CPU shadow memory, texture decode caches and readbacks are distinct
owners, and draw order is part of correctness. The Vulkan development log uses
paired software/GPU pictures, not just a successful build, to identify drift.
Its reported remaining interpolation differences are not evidence of an exact
renderer or a guarantee that its game-specific HUD code fits Ar tonelico.

Our wgpu renderer already has `Identities`, `stamp_pages`, `id_upload`, `id_clut`
and a current-slot palette certificate. It uses content identities rather than
Grandia's monotonically changing per-block write stamp. Complete same-content
uploads can reuse an identity; partial-word uploads must mix in the old identity.
The native painter's authoritative VRAM storage and queue ordering are different
from Grandia's D3D CPU-shadow/surface model. Copying its owner map or replacing
our renderer wholesale would add a second, inconsistent source of truth.

**This change imports the validation discipline, not the D3D renderer.** No
Grandia implementation or game data is copied. Grandia's code is MIT, copyright
(c) 2026 GranasSabre; any later source import must preserve its complete
[license notice](https://github.com/GranasSabre/Grandia3-OpenSkies/blob/0620fd911f4966a79f52cf3ac683b678b10e90ff/LICENSE).
The production snippets exercised here remain covered by the existing
ps2-native-recomp/runtime attribution.

## Implemented regression

`tests/test_vram_coherence.py` extracts the current production functions from
`gpu.cpp`, and the separate CPU GS swizzle builder and `read_pixel`/`write_pixel`
from `gs.cpp`. It compiles them with `tests/vram_coherence_cpu.cpp`. There is no
second hand-maintained copy of the identity or certificate algorithm.

The deterministic CPU byte oracle checks:

- All 13 supported color/depth/indexed formats, full and split rows, subword
  writes, unaligned bases, the last physical block, 4-MiB wrapping and GS
  coordinate wrapping. Changed physical bytes must not retain the old identity.
- Identical full-block upload after a draw restores the reusable content ID.
  CT24/8H/4HL/4HH retain the identity contribution of their untouched bits.
- Every source pixel of CSM1/CSM2, 16/256-entry, CT32/CT16/CT16S palette loads:
  a modified source cannot reuse the old palette certificate.
- Flushed draw/copy page stamps including wrap, pending framebuffer and depth
  writes, whole-memory/state invalidation, and a disjoint page that should not
  invalidate the certificate.
- Unsupported owners (live memory, hardware drawing/cache, HD textures) and a
  disabled decode cache refuse reuse, preserving the existing fallback.
- All 32 palette starting groups, destination wrap and preservation of the
  inherited historical slot, including groups not written by the current load.

Four negative controls remove upload stamps, draw stamps, open-batch checks,
or inherited palette history. Each must be rejected by the same executable.
A build error or sanitizer crash does **not** count as catching a mutant.

Run from the repository root:

```sh
python -m pytest -q tests/test_vram_coherence.py
AT1_UI_SANITIZE=1 python -m pytest -q tests/test_vram_coherence.py
```

`CXX` selects the compiler. `AGENT_OUT_DIR`, when provided, receives
`vram-coherence.json` with check counts and SHA-256 of the extracted source.
On ptrace-based runners only, LeakSanitizer may require
`ASAN_OPTIONS=detect_leaks=0`; address and undefined-behavior checks remain active.

## Scope and next gate

These are synthetic CPU differential traces, not captured retail-game frames.
They validate memory identities, palette ownership and conservative refusal,
not GPU command execution, barriers, visual font quality, frame timing or
readback synchronization. No production feature gate changes. The original
rendering path remains available exactly as before.

The next renderer change still needs same-state retail captures: identical
save/input stream, baseline versus candidate at scale 1, full frame hashes and
pixel differences, then higher-scale comparison. Keep palette/VRAM dumps and
submission boundaries with the first differing frame. A GPU optimization must
not become default merely because these CPU tests pass.
