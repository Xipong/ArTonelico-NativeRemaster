# Direct DDS base-level intake in the production HD consumer

The production `at1::hd::Consumer::lookup` previously read each selected DDS into
a complete temporary byte vector, then allocated and copied the base BC payload
into `Image::blocks`. Files with mip chains also read and retained the lower mip
payloads temporarily, although the current HD painter consumes only the base
level. A 4096×4096 BC3 image therefore needed a roughly 21.33 MiB staging vector
while its final 16 MiB block vector was also live.

`native/at1_hd_textures.cpp` and its runtime mirror now use one private DDS layout
validator for both `parse_dds` and file intake. The file path opens the selected
DDS once, validates its legacy or DX10 header against that handle's complete
length, and reads the base-level blocks directly into their final vector. The
file size is checked again on the same handle before publishing the image.
Lower-level payloads are not explicitly read or copied; ordinary stream/OS
buffering may prefetch bytes. There is no change to BC decoding or sampling.

The shared validator preserves the existing dimensions, pixel-format, colour
space, alpha-mode, shape, mip-count, mip-capability and exact payload-size
requirements. A missing/truncated mip tail or extra bytes still reject a file,
even when its complete base level is present. Oversize intake remains bounded
at 128 MiB. Short header/base reads or a changed final length reject the lookup.
This is not an immutable-file snapshot: concurrent same-length rewrites are not
authenticated, just as the earlier reader did not authenticate them.

The actual consumer remains `Consumer::lookup` → `plan_hd` → the existing GPU
arena and BC sampling path. Localization/correction/HD precedence, exact content
keys, original GS fallback, palette and VRAM coherence, cache budgets and pinned
ownership rules are unchanged. Neither another loader API nor a parallel cache
was added. This improves a native host asset consumer; GS/VU rendering is not
replaced and an original-resource AssetId is not inferred from a DDS key.

## Cache admission before payload reads

The follow-up to the streaming implementation checks the validated base-level
size against the fixed cache budget and currently pinned images before creating
an `Image` or allocating/reading its block vector. A known over-budget file is
negatively cached as before. Temporary pressure remembers the required size;
repeated lookups do no file I/O until existing owners release enough space.
The successful path still allocates one retained base vector and uses the same
layout validator, same-file extent check and GPU consumer.

`Stats::dds_read_bytes`, also printed by `Consumer::report`, counts bytes
returned by header/base-level stream reads, including partial failed reads.
It does not count OS prefetch, physical storage traffic or GPU upload. A refused
legacy-header candidate consumes 128 bytes through this reader; a DX10 header
needs 148. No base-sized allocation occurs for fixed-budget or pinned refusal.

The added production intake fixture verifies BC1/2/3 and legacy/DX10 payloads,
malformed mip declarations, oversized sparse files, allocation pressure and
retry. Its test allocator changes the actual opened file at base-vector
allocation: base truncation, removal of a declared mip tail and append are all
refused before eviction or publication. Resident images and accounting remain
intact on those failures. There are no production mutation hooks.

For a 1024-square BC3 fixture with mips, the complete file is 1,398,256 bytes,
the retained payload is 1,048,576 bytes and this reader consumes 1,048,704 bytes.
The fixture observes exactly one allocation at least as large as the base level.
The initial admission suite, preserving the earlier streaming and allocation
tests, passed **10 tests** in both normal and ASan/UBSan builds. The intake case
executes 1,087 C++ checks. These are CPU consumer checks, without retail textures
or GPU execution.

### Atomic metadata allocation

A further failure injection found that allocating the cache map node after
loading and accounting an image could throw outside the intake error boundary.
The failed insertion left `cachebytes` accounting for an image that the cache
did not own; an admission needing eviction could also discard old residents
before that failure.

Cache node/key/bucket allocation now precedes file intake, image allocation,
eviction and accounting, inside the same error boundary. A transient
`std::bad_alloc` removes the incomplete entry, records cache pressure and leaves
resident images intact. A later lookup retries normally. Invalid DDS and
fixed-budget refusals retain their existing negative-cache behavior.

The test allocator sweeps every real allocation after exact-key selection,
without depending on a library-specific node size or allocation order. It
checks an empty cache and a cache containing two reclaimable images, then
requires a successful same-key retry after every injected failure. Request
memo construction and source-key hashing precede this admission boundary and
are outside the scope of this failure sweep.

The expanded suite passes **11 tests** in both normal and ASan/UBSan builds,
with **10,214 C++ checks**
across nine semantic modes plus the separate allocation regression. The new
metadata mode executes 1,647 checks and injects 21 failures (11 in an empty
cache and 10 with residents), each followed by a successful retry. The strengthened
intake mode executes 1,253 checks: mutable/truncated files preserve an unpinned
resident that the intact candidate must evict at the exact same budget. Both
C++ builds enable `-fno-sanitize-recover=all`, making diagnostics fatal; no
ASan/UBSan diagnostics were observed in the merged run.

The separate [cache-admission comparison](hd-cache-admission-benchmark.md)
pins the already-streaming `4ff8af1` baseline and `a88201c` candidate. It records
read-syscall bytes and process peak RSS for fixed-budget and pinned refusals,
with an executable driver and source digests. It does not reuse the successful
lookup timing measurements below as evidence for the later admission change.

## Measured allocation and intake scope

`tests/native_hd_dds_intake_bench.cpp` compiles against the actual production
consumer. It generates a synthetic 4096×4096 BC3 file with its full 13-level mip
chain, configures the exact-key resolver, and times one uncached lookup. The file
was just written, so the OS file cache is warm. Prior VRAM-shadow and fixture
setup allocations are excluded. The fixture validates every base word, the
replacement key, successful load count and retained cache size after timing.

Nine rounds alternate the baseline `17adcf2` and changed source, compiled with
the same GCC 14 C++20 `-O3 -DNDEBUG` settings. Requested C++ allocation storage
is counted while lookup runs, including the overlap between live allocations.
The counter excludes its own tracking headers, allocator overhead, stack,
previous setup allocations, RSS and GPU memory.

| Cold Consumer lookup, warm OS file cache | Baseline | Direct base read |
| --- | ---: | ---: |
| Complete DDS file | 22,369,776 bytes | 22,369,776 bytes |
| Retained base BC blocks | 16,777,216 bytes | 16,777,216 bytes |
| Peak requested C++ storage during lookup | 39,156,027 bytes | 16,785,599 bytes |
| Largest allocation | 22,369,776 bytes | 16,777,216 bytes |
| Allocation calls | 17 | 16 |
| Median measured lookup time | 39.717 ms | 11.735 ms |
| Range across nine rounds | 27.448–132.182 ms | 10.408–13.594 ms |

These measurements show the removal of the file-sized staging allocation and
a 3.38× median improvement for this specific cold-load workload. The shared host
had no fixed CPU affinity and the baseline includes a large timing outlier.
There is no game FPS, GPU timing, frame-tail or process-memory conclusion.
Physical disk I/O was not measured; the environment does not permit `ptrace`
for `strace`. Full results, source/header/fixture digests and compiler details
are in [hd-dds-intake-benchmark.json](hd-dds-intake-benchmark.json).

## Reproduction and regression coverage

From the repository root, compile the common fixture against each revision's
source/header pair and alternate runs using fresh directories:

```sh
g++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Werror \
  -I native -I src -I upstream/runtime/runtime/src/gs/gpu \
  tests/native_hd_dds_intake_bench.cpp native/at1_hd_textures.cpp \
  -o /tmp/at1-hd-dds-intake
/tmp/at1-hd-dds-intake /tmp/at1-hd-dds-fresh 4096
```

`test_texture_overrides.py` compares production file lookup with the memory
parser and independently expected block words for BC1/BC2/BC3, legacy/DX10,
single pixels, non-power-of-two dimensions and multi-level mip chains. It
rejects short headers, incomplete tails, extra data, unsupported DX10 forms and
invalid extents. Existing precedence, negative-cache, pinned-owner, palette and
reconfiguration checks continue to exercise the same consumer. A separate
1024×1024 allocation regression requires a single base-sized large allocation
and a small bounded overhead; it deliberately has no timing threshold.

```sh
python -m unittest discover -s tests -p test_texture_overrides.py -v
AT1_HD_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
  python -m unittest discover -s tests -p test_texture_overrides.py -v
```

The initial streaming validation at `4ff8af1` passed all **9 tests** under
sanitizers, including **7,314** semantic fixture checks plus the allocation
regression. AddressSanitizer and UndefinedBehaviorSanitizer
were enabled; LeakSanitizer was disabled in this environment. These fixtures use
a synthetic linear locator. They do not establish retail texture correctness,
hardware swizzle behavior, real GPU output or game regression acceptance.
