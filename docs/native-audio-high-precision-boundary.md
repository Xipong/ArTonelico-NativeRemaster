# High-precision music: verified boundary and missing contract

Source audit: main df03dfa02460c539005edd6e05b482db370cb056. This is a
code-path audit, not a live playback capture or an implementation of 24-bit audio.

## Existing path

1. `ReplacementRequest` owns planar signed-16-bit staging at the EE decoder
   publication boundary. It has archive/member, source frame offset and original
   header identity. It does not identify the eventual output device frame, gain,
   pause state or an isolated music bus.
2. The original CRI transport consumes those queues and produces PCM16 ADMA input.
   `spu2.cpp::feed_input` copies the driver output into its circular input queue,
   preserving DMA progress, completion and compatibility-visible RAM rings.
3. `render_input`/`render_inputs` consume that queue at SPU sample ticks, apply
   signed per-channel BVOL and feed dry/wet buses. Voices and reverb share the
   buses. `tick` applies master volumes, sums both cores, writes compatibility
   rings/IRQs, then clamps the sink to signed 16 bits.
4. `system::set_audio_sink` forwards this combined signal to the host. SoundPipe
   and SDL currently consume PCM16/stereo/48000 Hz. Changing SDL to float cannot
   recover precision already discarded upstream.
5. The optional native CRI Session is also a PCM16 source/mixer path. Its actual
   module tests establish queue/clock/refill behavior, not independent high-
   precision music routing or a qualified replacement global SIF server.

## Why a parallel player is not enabled

Starting a second player on the decoder callback would confuse decoded frames
with played frames. The original queues, native mixing, ADMA buffering and host
queue all introduce separate latency. It also leaves the original music audible.
Muting all ADMA input is not a proven per-track mute and can remove other streamed
content. Subtracting music from the final mixed samples cannot undo saturation,
integer rounding or reverb. Neither approach is a safe fallback.

## Required contract for an isolated native music bus

- Establish a generation-bound correspondence from game archive/member through
  CRI channel ownership to consumed source frames, not only decode publication.
- Carry pause/resume, stop, loop transitions and gain events in that same sample
  clock. Keep both channels under one cursor and reject ambiguous ownership.
- Suppress only the identified original music contribution before shared mix/DSP,
  while retaining all queue, DMA, IRQ, status and game-time side effects.
- Preserve the original PCM until a replacement block and its output slot can be
  committed atomically. On stale generation, missing data or uncertain alignment,
  use original audio for that same slot, not an independently guessed restart.
- Introduce a higher-precision source and mix/output contract together. Do not
  silently accept 24-bit assets through the existing int16 API. Preserve explicit
  rate/layout restrictions until resampling/channel policy is verified.
- Keep file I/O off the device callback; use bounded producer buffering with one
  timing owner. Reset/load and output underrun must invalidate or reconcile that
  ownership, never run a free-running second player.

Minimum live evidence is a normal track start, pause/resume, volume transition,
stop/restart and a real loop, with matched owner/control/consumption positions and
no lost control events. Current loop capture alone is not the ADMA attribution
proof. Actual listening through the intended Pro Logic II decoder remains needed;
anti-phase synthetic tests do not certify Dolby behavior.

Until those contracts are proven, the existing PCM16 nonloop provider and original
fallback stay enabled as before. The narrow native Session gain control advances
real transport functionality without pretending that the high-precision boundary
or game takeover has been solved.

## Correlating an original track with observed clocks

The existing passive trace summary now groups successful StartAfs calls by a
capture-local generation and archive/member identity. It requires the matching
original saved arguments and handle status 1 at `3AA4A8`; an entry hook alone is
not success. The nested original Stop at return address `3AA408` is distinguished
from an independent stop. Reusing a handle starts a new generation rather than
joining two tracks. The output does not include raw handle bytes or addresses.

For each generation the summary associates pause/volume/loop-flag commands with
original GetTime returns and scalar host clock snapshots. It reports lost
controls, missing clocks, invalid time denominators, original-time rewinds,
host-clock discontinuities and host drops/underruns. This correlation is only an
observation; `playback_synchronized` and `replacement_allowed` stay **false**, even
when no issue is found. Header/loop geometry must still come from the separate
loop witness; a capture-local generation is not a saved-game identity.

The pinned original time path explains why this restriction matters:

- `3A7C90` obtains published samples from `T+44`, subtracts an estimated native
  queue occupancy (`3B8D60`) and EE PCM queue occupancy (`3A8EA0`), with handle
  baseline corrections at +164/+168. These are not output-device timestamps.
- `3A7E28` can use the guest ticker at `8D4B00` and saved values +156/+160 to smooth
  time. A pause freezes that estimate; correction against the queue-based result
  remains part of the original routine.
- `GetNumSmpl` reaches `398D08` through the decoder owner. It is the source's
  declared sample count, not a per-track count of samples heard at the DAC.
- SoundPipe's nominal consumed position can jump under flush/WSOLA. It is a
  combined output clock, not an isolated music bus clock.

For a local capture, move any previous `diagnostics/native-music-trace.json`
out of the selected user-data directory first, then run in PowerShell:

```powershell
$env:AT1_NATIVE_MUSIC_TRACE="1"
.\ArTonelicoLauncher.exe
Remove-Item Env:AT1_NATIVE_MUSIC_TRACE
python tools\summarize_music_trace.py "path\to\user-data\diagnostics\native-music-trace.json"
```

Use a short start/pause/resume/volume/stop sequence and exit normally. Existing
capture limits and explicit loss counters still apply; this does not silently
turn on capture in ordinary launches. Do not infer successful playback from
synthetic summary tests or from a clean metadata-only trace.

## Opt-in production ADMA/output witness

The same `AT1_NATIVE_MUSIC_TRACE=1` switch now enables scalar instrumentation in
the actual SPU2 input and output path. Each retained original game event includes
`clock.adma`, so its game identity/control observations, EE clock, IOP input
consumption and host queue observation share a bounded trace record. No separate
PCM recording, game-data export, network access or device callback file I/O is
introduced. Ordinary launches take disabled branches only; there is no diagnostic
allocation, locking or per-sample work while disabled.

The witness records, per core:

- `accepted`: real ADMA payload frames copied into the owned input queue;
- `padding`: alignment silence inserted when starting an empty input ring;
- `consumed`: input frames removed by the actual scalar/SSE2 mixer consumer;
- `discarded`: queued frames cleared by disabling ADMA;
- `queued`: the resulting queue depth.

Within one valid epoch, `accepted + padding - consumed - discarded == queued`.
Padding is intentionally separate: counting it as decoded music would shift the
inferred source position. `output_frames` counts complete SPU2 mixed batches;
`sink_frames` counts frames passed to an installed sink. `iop_cycles` is the
original IOP scheduler coordinate, not an invented EE or wall-time conversion.
Neither counter proves that a physical audio device has played those frames.

Reset creates a new epoch. Save-state loading invalidates the witness, including
failed/partial load attempts: restored queue contents have no observed ingestion
baseline. Restart capture for an uninterrupted run after loading. A counter
exhaustion or missed producer update also invalidates the witness rather than
wrapping or hiding a gap. The observer uses fixed storage and nonblocking lock
attempts; contention never stalls playback. Snapshot contention yields an invalid
snapshot; a lost producer update remains sticky until explicit reconfiguration.

The local summary checks epoch changes, monotonic counters and queue accounting.
It still never authorizes replacement. These counters describe shared cores,
not isolated music. Matching a decoded track to a specific native queue/ADMA span
and validating live loop/pause transitions remains necessary before takeover.

Checks use the real production `spu2.cpp` DMA, tick, sink and state paths, comparing
existing PCM, saved state and DMA/IRQ schedules with the scalar reference. They
also cover padding, ADMA-off discard, load invalidation, disabled operation,
counter overflow, contention and bounded production JSON export. This is
synthetic production-path evidence, not a captured retail playthrough; the CRI
module itself is unchanged by this diagnostic slice.
