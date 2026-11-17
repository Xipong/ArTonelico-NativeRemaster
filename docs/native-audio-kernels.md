# Consumed native audio kernels

The production SPU2 voice adapter now passes complete sample-bank blocks to
`runtime/src/iop/native_adpcm.hpp`. The codec receives eight encoded words and
two predictor samples, and produces 28 signed PCM samples. It has no register,
guest-memory, DMA, IRQ, scheduler or loop dependency. All 48 production voices
consume it through `spu2.cpp::decode_block`; this is an active replacement of the
old in-place hardware-coupled decode loop. Guest block/end/loop metadata remains
in the adapter. Signed predictor multiplication is widened before evaluation.

Sample-bank DMA also publishes bounded contiguous host spans. A transfer is
split at both IOP and SPU RAM mirror boundaries, with byte-granular splitting
for an odd IOP address. This removes per-halfword pointer routing and prevents
reading or writing IOP padding across the final byte. Transfer accounting uses
64-bit lengths. IRQ publication still precedes the transfer; TSA and DMA
completion retain their original ordering and guest-clock delays. An empty ADMA
request completes in its FIFO without synthesizing a stereo frame.

The active ADMA refill also consumes `native_pcm.hpp::interleave`: eight stereo
frames at a time on SSE2, with an exact scalar tail/portable branch. The owner
splits its destination ring into contiguous spans and publishes matching planar
RAM spans with bulk copies. A wrapped IOP input uses two bounded copies. Counts
and completion are published after the full refill, preserving pending DMA and
the existing 48 kHz consumer clock. No queue or extra audio sink is introduced.

## Wet mixer state

The previous reverb output used to interpolate 24 kHz wet samples into the
48 kHz sink was a `tick()` local static. It survived reset and was omitted from
savestates. A production wet-output fixture reproduced both defects: reset and
all three cold restore continuations failed before the fix.

Both cores' preceding wet samples now belong to explicit mixer state. Reset
clears them and the counted SPU2 RAM trailer serializes them:

| Format | Non-addressable trailer | Loading behavior |
| --- | --- | --- |
| Legacy RAM only | None | Zero Gaussian and wet history |
| `spu2g01` | Tag + 288 bytes of Gaussian history | Preserve Gaussian history; zero wet history |
| `spu2g02` | Tag + 288 bytes of Gaussian history + 16 bytes of wet history | Restore both exactly |

The current trailer is 312 bytes. Addressable RAM, `Voice`/`Core` POD layout and
following serialized sections are unchanged. Missing historical samples in an
old savestate are unavailable; their zero initialization is deterministic rather
than dependent on unrelated playback. Unknown lengths/versions and truncation
are rejected.

**Compatibility:** old RAM-only and `spu2g01` savestates load in this version.
The strict `spu2g01` reader rejects new `spu2g02` savestates, so new quicksave files
require the updated runtime. This concerns runtime savestates, not memory-card
campaign save data.

## Focused checks

- Native codec: 3,080 independent PCM, predictor, filter/shift, clipping, wrapped
  block and loop-owner checks; optimized GCC and UBSan pass.
- Public sample-bank DMA: 86 mirrored-memory, odd endpoint, IRQ/TSA/completion
  and empty ADMA checks; optimized GCC and ASan/UBSan pass. Leak checking was
  disabled because the executor runs under ptrace; address checks remained on.
- Existing production ADMA input contract: 407 checks pass.
- Native planar refill: 504 checks pass in SSE2, portable scalar and ASan/UBSan
  builds, including odd frame counts, unaligned sources and both ring boundaries.
- Wet state: 21 checks pass in optimized GCC and UBSan, including both active
  cores, cold restore, reset, both legacy formats and malformed trailers.
- Existing production voice quality fixture: 44 checks pass, covering Gaussian
  interpolation, 48 independently pitched voices and cold interpolation state.

The new Python wrappers use a temporary test directory and accept `AT1_RUNTIME`,
`CXX` and `AT1_AUDIO_SANITIZE=1`. They require no game assets or audio device.

The guest ADXT command/status layer, streaming ownership, sequencer and hardware
control shell remain. The standalone ADX decoder is not enabled by this change.
These checks establish synthetic production-consumer behavior, not campaign
listening quality, full native music playback or measured game-level speedup.
