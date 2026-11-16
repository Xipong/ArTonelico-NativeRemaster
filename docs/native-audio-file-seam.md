# Native audio/file seam: shared bounded IOP read publication

## Delivered slice

`upstream/runtime/runtime/src/iop/read_publication.hpp::publish_read` owns
publication of completed, separately staged host reads into IOP memory. It is
consumed by four production bodies:

| Consumer | Publication boundary retained |
| --- | --- |
| `io.cpp`, registered `ioman` **#6 `read`** | After positive `io::read`, before the result register; replaces the previous local guarded one/two-copy implementation |
| `cdvd.cpp`, **`kJobCdRead`** / `sceCdRead` | After the scheduled job's ready check and complete sector read, before `finish_read` wakes sync waiters/calls the callback |
| `cdvd.cpp`, **#57 `sceCdStRead`** | After the complete sector read, before stream-position advancement/result; its existing active/count/first-2-MiB destination checks remain |
| `cdvdfsv.cpp`, **`kJobFsvIopRead`**, RPC `0x80000595` method `0x0D` | After the scheduled job's ready check and complete sector read, before `sif::complete_call` |

The three disc consumers no longer call hardware-routed `write8` per byte for
confirmed ordinary RAM. Contiguous publication takes one `memcpy`; RAM mirror
crossings take bounded chunks, in original store order. The helper supports
several wraps, not just the current consumers' at-most-2-MiB requests. It adds no
allocation, request cap, source read, cache, job or serialized field. This is an
active file/data-transfer consumer change, not a trace or new audio route.

### Inspected consumers not changed

There are no standalone `fileio.cpp` or `iopheap.cpp` here: both live in
`iop/sif.cpp`. Old/async FILEIO reads already publish with `memcpy` to **EE** RAM
plus `watch_span`; they do not have IOP `write8` routing to remove. IOPHEAP
method 3 already stages independent 64-KiB reads and uses
`libs.cpp::put_ram`, whose contract **always masks into RAM**, logs a crossing,
and does not perform hardware/watch byte routing. Replacing that owner with the
new guarded publisher would change its non-RAM-address behavior. Both remain
unchanged, as do cdvdfsv's already-bulk EE reads. The new helper is only for the
four read consumers that previously published using routed byte stores.

The concrete audio-side caller is the retail `modules/ezmidi.irx.lzr` in
`fpack/modules.fp` in `RPK.BIN`. The source audit reads those bounded members
through the existing PAK validator, verifies their decoded SHA-256 values and
finds EZMIDI's `ioman` imports **4/5/6/8** (open/close/read/seek). Its executable
ELF section has a **JAL at file offset 7176 to the read import stub at 14256**.
`iop/kernel.cpp::link_imports` resolves that library/index to the registered
consumer when there is no guest library override. This proves a real retail
sound-module file-loading dependency. It does **not** establish that a particular
live cue selected EZMIDI's file-loading entrypoint rather than a memory-loading
entrypoint. A guest-provided ioman override still wins and is unchanged.

Pinned decoded EZMIDI: **22625 bytes**, SHA-256
`a5019b526ab8768798f2f1ba98eee54d6c03ac02e693ce15d4d62bfa1025b56b`.
The ELF is the supported `SLPS_256.04`, SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
The audit also pins `cri_adxi`, `libsd`, `modhsyn` and `modmidi`; their full
imports and hashes are in its compact JSON output, not reconstructed from names.

### Preserved contract and fallback

| Condition | Publication |
| --- | --- |
| Successful staged read; watch disabled; the entire returned span lies in physical `[0, 0x00800000)` | Native chunked copy, retaining all 2 MiB RAM mirrors and cached/uncached aliases; later mirror bytes overwrite earlier ones in original order |
| `g_watch_hi != 0` | Original `write8` loop, including per-store diagnostics |
| Scratchpad, MMIO, a span leaving the 8 MiB RAM alias window, or uint32 address wrap outside that window | Original routed byte loop, in original order; not blindly masked to RAM |
| Zero result, EOF or negative fd error | No staged-data publication |
| Native CRC/truncation exception, including a failure after a good block | No staged-data publication, completion, stream-position advancement or return-register update; file reads retain fd position. Existing pre-read status/error writes are not moved |
| Legacy short/false backing read | Existing sector zero-padding/return convention, then the same successful publication |

Each consumer's **2 MiB request/allocation cap**, complete staging buffer,
read-before-copy boundary, source lookup, backing-read callback, native exact
reads/CRC cache, raw-disc fallback, return value, file/stream position and saved
format remain unchanged. No second cache, source index, public transfer API,
codec, queue or saved field is introduced. The helper does not debit guest
instructions or create/remove IOP jobs. `ioman` and `sceCdStRead` remain
synchronous; `sceCdRead` and the IOP RPC remain asynchronous at their existing
job boundaries. Readiness probes, 1000-us retry, busy/status, waiters/callbacks
and RPC completion ownership remain at their original call sites. The host
executes less copy work, not a different emulated audio timeline. No measured
FPS/load-time or listening improvement is claimed.

## Why whole ADX/SPU playback replacement was not enabled

A later implementation sprint adds an **active lower-level ADMA PCM gain/mix
consumer**, not whole ADX playback: see [native SPU2 input mixing](native-spu2-input-mix.md).
The driver/command/backend boundaries below remain unresolved.

The existing `iop/native_adx.cpp` supports unencrypted encoding 3, v4, 18-byte
blocks, 4-bit **48 kHz stereo** and authored sample loops. Runtime references to
its namespace are confined to its own implementation/header; CMake compiles it,
but no production audio sink consumes `Decoder::render`. Decoder correctness
alone cannot supply the original driver's transfer ownership and status timing.
`native/at1_native_music.*` and `tools/instrument_audio_units.py` remain passive:
the original instructions, calls, polling, clock and guest state still execute.

The actual retained `RU-route/native-music-trace.json` from
`at-native-candidate-qa-67bc4d0db74d45dbb353e08b34bb1595/kept/out/candidate-evidence.zip`
was inspected again: **55184 observed, 2048 retained, 53136 dropped**;
**1024 GetStat entries at `0x3A7A58` and 1024 returns at `0x3A7A74`**, no other
retained PCs. That capture cannot prove Start/Stop/Pause/loop/fade/completion or
consumed-sample clock ownership. The newer bounded trace policy improves future
capture, but does not recover those missing events from an old capture.

The previous read-only format report (`at1-audio-formats-f6c3d75e7fca42c39135a498de39e7a1`)
records 121 STREAM members as stereo/48 kHz, 104 loop headers, and 190 SSE members
as mono/24 kHz. These are **prior static metadata**, not a new playback run.
The current stereo-only decoder cannot replace the SSE family. No stereo
conversion, resampling, gains, double-playback suppression or speculative loop
clock was added.

## Remaining hardware/compatibility boundaries

| Boundary | Actual owner and reason it remains |
| --- | --- |
| CRI ADX commands | Retail `cri_adxi` imports `libsd` #4/5/6/11/17/18/19/20/26/28 plus SIF, semaphore/thread, interrupt and vblank services. It has **no ioman or cdvdman import** in this audited module; EZMIDI's file seam must not be misreported as CRI's hardware streaming step. Guest command execution and decoder/PCM correspondence are not replaced. |
| Sequenced/banked audio | `ezmidi` imports `modhsyn`, `modmidi`, `modsesq`, `modsein` and `libsd`; `modhsyn` also imports `libsd`. The changed file-copy consumer does not execute their sequencer, synth, effects, voices or envelopes natively. |
| SPU registers and DMA | `iop/hw.cpp` routes `0x1F900000..0x1F900800` to SPU2 and DMA channels **4/7** to `spu2::dma`; channel stop still calls `dma_stop`. Guest `libsd`, register writes, DMA completion interrupts and their waiters remain authoritative. |
| ADMA input | `spu2.cpp::feed_input` consumes up to 1024-byte planar chunks into a **512-frame** input ring, preserves IOP mirroring, updates transfer addresses/counts and schedules DMA done at `now()+32` only when a transfer is exhausted. `dma_stop` drops pending transfers. No direct host decoder writes into this ring. |
| SPU mixing/clock/state | `spu2.cpp::tick` renders two cores, 24 voices each, envelopes/interpolation/routing/reverb and ADMA input; emits **32 frames per batch**, advances by **768 IOP cycles/sample**, and schedules `kJobSpuTick`. Its RAM, voice, input-ring, transfer and interpolation-history state remain unchanged. Ordinary DMA retains `now()+64+words/4` completion. |
| Host/device | `system.cpp::set_audio_sink` delegates to `spu2::set_sink`; SPU tick output still reaches the host SoundPipe/SDL route. No extra native music sink or muting is installed. Host presentation cadence is not an audio sample clock. |
| Disc I/O scheduling | `cdvd.cpp` retains `kJobCdRead`, waiters/callbacks and `400 + sectors*250` microsecond model; `cdvdfsv.cpp` retains RPC jobs, ready retries and `400 + sectors*200` model. Their completed-read publication now shares the guarded RAM owner, without moving read/job/completion/state boundaries. |
| FMV/video | The retail inventory contains `.SFD` movies, not proof of a standalone video replacement contract. Guest demux/player code still feeds EE IPU registers/FIFO via `hw.cpp`; `dmac.cpp` channels **4 input / 3 output** retain QWC/chain state and completion. `ipu.cpp` retains bit cursor, busy/starvation, VLC/DCT/IDCT/color conversion, output draining and INTC **8**. IDEC explicitly waits for its `kEventIpuDecode` boundary before work. IPU command/FIFO/state semantics and the subsequent guest upload/draw path remain intact. |
| AV synchronization | No capture here binds SFD timestamps, guest presentation, IPU output, ADX status and actually consumed SPU samples across start/seek/pause/end/state restore. Replacing an entire SFD player, guest driver or SPU with host playback would invent this missing contract. |

This table audits source ownership and exact retained boundaries. It does not
claim that every hardware mode or movie has passed game acceptance.

## Verification

### Current implementation sprint: compile and minimal boundary smoke only

`tests/test_iop_read_publication.py` compiles production `io.cpp`, `cdvd.cpp`
and `cdvdfsv.cpp` with C++20, `-O2 -Wall -Wextra -Werror`, then executes their
registered HLE/job/RPC bodies through `tests/iop_read_publication_cpu.cpp`.
Disc reads/readiness, scheduler clock/jobs, SIF completion and `write8` routing
are controlled fixtures, not a real drive, IOP interpreter or MMIO device.

**1 passed / 169 C++ checks**: all four consumers; contiguous and mirrored/KSEG
RAM; an admitted multi-wrap span and full 8-MiB alias window; exact upper edge
and window exit; watched stores; scratchpad/MMIO and uint32 wrap; ioman request
cap/fd advancement/failure position; scheduled delays/job payloads and 1000-us
ready retries; staged failure without publication/completion/saved-state change;
publication before waiter/callback/RPC completion; legacy false/zero-padded
sector result; stream admission/position/failure behavior. The backing reader
also checks RAM before supplying its staged bytes and records attempt counts.
Failure recovery in the fixture explicitly re-invokes the same handler; the
production code gains no new automatic exception retry.

```sh
W=/home/xipong/agent-work-main
cd "$W/projects/ArTonelico-NativeRemaster"
$W/scripts/agent-storage run --task at1-iop-read -- \
  $W/scripts/agent-python -B -m pytest -p no:cacheprovider -q -s \
  tests/test_iop_read_publication.py
```

Receipt: `logs/agent-runs/at1-iop-read-d01b18ee97d04ab6b837c04667c4d2ee`.
No full suite, benchmark, game, visible desktop or real-data campaign was run
for this extension, as requested. Existing native/raw CRC/truncation fixtures,
strict sanitizers, full-runtime/Windows compilation, source/package binding and
live audio/game/state acceptance are deferred to consolidated parent QA.

Integration: the new header is internal/header-only; existing translation
units include it directly, so no new CMake source or public API is required.
The parent must include `runtime/src/iop/read_publication.hpp` alongside the
changed consumers in any explicit runtime source/receipt binding inventory.
No build, package or binding scripts were changed by this slice.

### Prior ioman-only evidence (not rerun for this extension)

`tests/native_audio_file_cpu.cpp` executes the **actual registered production
`ioman` #6 body**, linked with production `io.cpp`, `disc.cpp`, PAK reader,
`libs.cpp` and state serialization. HLE registration and the `write8` hardware
boundary are controlled fixtures; the latter records calls and models the
source RAM-vs-non-RAM routing. It does not run the IOP interpreter, real MMIO,
EZMIDI module, sequencer, SPU2, game, GPU or audio device.

Covered: contiguous and mirrored/KSEG RAM, full 2 MiB admission, requests larger
than the cap, sector/block edges, watch fallback, scratchpad/MMIO routing,
physical-window exit, uint32 wrap, partial EOF/empty/zero/error results,
37-byte fd-state byte equality/restore, multi-block CRC failure and post-open
truncation without publication, fd usability after failures, and legacy short/false reads.
For positive ordinary RAM transfers the fixture requires **zero `write8`
dispatches**; for fallback transfers it requires exactly the returned byte count.

```sh
W=/home/xipong/agent-work-main
P=$W/projects/ArTonelico-NativeRemaster
PAK=$W/builds/ArTonelicoNative/private/game-data/retail-2f0a3fe2-v16/disc.at1pak
cd "$P"
$W/scripts/agent-storage run --task at1-audio-file \
  --keep out/audio-file-source-audit.json -- \
  env AT1_AUDIO_SOURCE_PAK="$PAK" \
  $W/scripts/agent-python -B -m pytest -p no:cacheprovider -q -s tests/test_native_audio_file.py
# Strict variant: additionally set AT1_FILE_IO_SANITIZE=1,
# ASAN_OPTIONS=detect_leaks=0:halt_on_error=1 and
# UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1.
```

Results on the delivered consumer:

- RED: old registered consumer fails the zero-byte-dispatch assertion, after
  successful compilation and matching published bytes; not a setup failure.
- Optimized: **6 passed**: five CPU cases / **512 C++ checks**, plus the static
  retail-source audit of five modules. Native/raw each execute 34 transfers.
- Strict ASan/UBSan: the same **6 passed / 512 C++ checks**, with
  `-fno-sanitize-recover=all`, no diagnostics; LeakSanitizer disabled.
- The static audit was then tightened to require the JAL and stub to reside in
  executable `SHT_PROGBITS` sections; its focused rerun: **1 passed, 5 deselected**.
  The CPU cases and compiled consumer inputs did not change.
- Existing file/module/LOADFILE/IOPHEAP suite: **18 passed**. This is separate
  regression evidence and is not an audio parity measurement.

Compact receipts under `logs/agent-runs/`:

- RED: `at1-audio-file-red-c3e51fdb153c4524b903af2f2e8b8783`.
- Optimized: `at1-audio-file-final-8b5f7452773140e9b392431b738733c1`.
- Strict: `at1-audio-file-final-asan-9c8e4ec373724a4397a0a7885b125ad7`.
- Executable-section source audit: `at1-audio-executable-source-37eb4acf19f7476191e22d237d5358c8`.

The PAK was opened read-only and its size/mtime were unchanged; decoded modules
were held in memory, not exported as assets. Synthetic fixtures and binaries
lived in owned temporary runs. Original assets, saves, ISO, HD content and visible
desktop input were not modified. Full runtime/Windows integration belongs to the
parent build; live audio, loop/event and AV-sync acceptance remains **unperformed**.
