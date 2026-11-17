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
