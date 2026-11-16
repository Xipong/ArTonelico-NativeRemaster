# Typed descriptors in the production HD consumer

`at1::hd::Consumer::lookup` used to convert all five request fields to decimal
strings and concatenate them on every draw lookup, even when the replacement
and its source were already cached. `Consumer::hash` independently serialized
the source layout and region for its source-digest cache. These temporary strings
were internal map keys, unrelated to the external DDS replacement filenames.

The two maps now use typed keys. A request key compares `tex0`, `texa`, `clamp`,
historical CLUT `slot`, and `mipmapped` exactly. A source key compares the original
low 34 bits of `tex0` plus the resolved region's origin and extent. Hash functions
pack named fields into initialized integer arrays; object padding never enters
the hash. Hash collisions still require full field equality.

The source cache retains its physical-page/bitplane revision contract. Palette,
TEXA and CLUT-slot changes still re-evaluate the replacement key while allowing
unchanged source pixels to reuse their digest. No VRAM address becomes an asset
identity, and the PCSX2-compatible content key and layer-selection policy are
unchanged.

The request memo also had a capacity-boundary defect: at exactly 2048 entries,
the next lookup cleared the entire memo even if its request already existed.
The bound now applies only when inserting a new descriptor. Adding descriptor
2049 still retires the old bounded set. A source revision still forces the
appropriate cached request to be checked again, including previous refusals.

## Measured scope

The standalone fixture `tests/native_hd_lookup_bench.cpp` runs the actual
production consumer against an isolated synthetic 4×4 CT32 source and BC3 DDS.
After 10000 warmup lookups it counts allocation calls and times 2000000 identical
cached lookups. The comparison uses the same fixture, compiler and flags for
baseline commit `46d53f91d9d630768f9124f0f7b09c55989807c1` and the changed source.
Nine rounds alternate process order to reduce ordering bias.

| Warm cached lookup | Baseline | Typed descriptors |
| --- | ---: | ---: |
| Median time per call | 101.790 ns | 18.457 ns |
| Range of round averages | 98.937–119.448 ns | 15.866–32.061 ns |
| Allocation calls per lookup | 1 | 0 |
| DDS loads per process | 1 | 1 |

The median call time is 5.51× lower in this workload. All rounds return the same
replacement key and payload checksum. Full round values, both revisions' C++
source and public-header hashes (including the key/equality definitions), shared
dependency and fixture hashes, compiler and execution scope are recorded in
[hd-lookup-cache-benchmark.json](hd-lookup-cache-benchmark.json).

This is a CPU microbenchmark of a warm lookup. It excludes source invalidation,
disk reads, decoding, cold map insertion, GPU execution and game simulation.
It does not establish an FPS improvement, end-to-end frame-time improvement, or
a new native drawing path. The allocation counter itself is common to both
builds; timings remain dependent on the host and concurrent load.

## Reproduction and checks

Compile from the repository root with GCC or Clang; the fixture's allocation
counter is confined to this benchmark executable:

```bash
g++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Werror \
  -I native -I src -I upstream/runtime/runtime/src/gs/gpu \
  tests/native_hd_lookup_bench.cpp native/at1_hd_textures.cpp \
  -o /tmp/at1-hd-lookup-bench
/tmp/at1-hd-lookup-bench /tmp/at1-hd-lookup-fresh 2000000
```

The output directory must not exist. To compare revisions, compile the same
fixture against each revision's source/header pair, use matching optimization
flags, and alternate fresh process runs. The fixture prints JSON and checks
payload/key availability plus the single-load condition; it has no timing gate.

`test_texture_overrides.py` adds cold-versus-cached request comparisons, changes
to every descriptor field, capacity reuse, retirement on insertion, and source
revision invalidation. The capacity regression fails on the baseline at
`full memo discarded existing hot requests`. Existing tests continue to cover
locale/corrections/HD priorities, corrupt DDS fallback, pinned cache pressure,
reconfiguration ownership and historical CLUT behavior. These SOURCE-only tests
use an explicit synthetic locator; they do not establish hardware swizzle or
visual correctness.

```bash
python -m unittest discover -s tests -p test_texture_overrides.py -v
AT1_HD_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
  python -m unittest discover -s tests -p test_texture_overrides.py -v
```

Both runs pass all 7 tests and 4489 fixture checks. The sanitizer run enables
AddressSanitizer and UndefinedBehaviorSanitizer, with LeakSanitizer disabled in
the execution environment. `test_native_hd.py` remains the broader CPU owner
suite for actual GS addressing, source regions, historical CLUT, swizzled formats,
physical bitplanes and renderer planning through its fake WGPU C API; it requires
the runtime's matching WGPU headers and is distinct from a real GPU/game run.

The full `test_native_hd.py` suite also completed in this environment with the
matching wgpu-native v29.0.1.1/WebGPU headers: **8 passed, 1 skipped** (the optional
original HD-pack intake). It compiled the production `gpu.cpp`, `gs.cpp`,
consumer and renderer helpers against the existing fake WGPU C API. This covers
all six supported source formats, CLUT-slot churn, source-region isolation,
disjoint bitplanes, changed and unknown copies, state reset, capacity retirement,
HD planning, BC sampling arithmetic, device-loss guards and unchanged no-pack
upload/readback/presentation behavior. No real GPU or game was used.
