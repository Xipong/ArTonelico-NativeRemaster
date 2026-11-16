# Native CRI output lifecycle qualification

This is a real native output-stage test, not full game music playback. No audio
device or production SIF endpoint is registered. The legacy output remains the
production owner until source-stream, timing and save-state handoff is qualified.

## Grounded protocol

The pinned EE function at `0x3b8184..0x3b81bc` sends RPC `0x40c` with one
sample-rate word (the actual fallback is 48000) and a one-word reply. In the
relocated IRX, `+0x14c8` calls `+0x1fac`, which constructs both output objects
through `+0x1e54` and `+0x5864`. Two 4096-byte rings are inside the module at
base + `0xec10` and `0xfc10`. Queue objects/vtables are produced by the actual
constructors, not synthesized by the test.

RPC `0x40a` configures a separate source-stream pool. Its globals are not needed
by this standalone output constructor path and remain zero for this test.
No fabricated stream-pool addresses are supplied. Initialization may already
start output 0. RPC `0x410` and `0x411` start/stop an output selected by index;
the typed wrapper restricts indices to 0 or 1 before entering the original code.
RPC `0x40d` releases the single initialization reference owned by the session.
Duplicate initialization is rejected instead of silently accumulating references.

Start installs the original CRI transfer handler through libsd26 and starts
looping PCM through libsd18. Stop uses libsd18 mode2 and restores its handler
ownership. The original code zeros the sample blocks on start. At this boundary
each 1024-byte group contains 256 signed16 little-endian left samples followed
by 256 right samples. This does not by itself establish the upstream ADX/EE
producer protocol.

## Typed session API

- `initialize_outputs_48k()` invokes the real output constructors once.
- `start_output()` / `stop_output()` invoke the real bounded output operations.
- `advance_outputs()` advances from the explicit caller-supplied EE clock and
  returns native playing flags, byte offsets, mixed-frame and half counters.
- `take_pcm()` advances once and takes actual interleaved stereo samples from
  the private native mixer queue. It rejects partial stereo frames and latches
  native failures. It never connects that queue to a sound device.
- `shutdown_outputs()` releases the owned initialization; reset drops all native
  tasks, events, queues and allocations together without changing global SIF/SPU.

Clock regression is rejected. The upstream EE-to-IOP `/8` conversion and
2000-IOP-tick completion policy are retained, not replaced with invented clocks.
The native host also charges execution work: in the pinned test initialization
has already mixed 10 frames before the EE clock catches up. Thus the test checks
the absolute sample count from host origin, not an incorrect extra-frame delta.

## Verification and limits

The private-input UBSan test executes real generated CRI functions: startup,
transport ownership, native output initialization, at least two actual input-half
transitions, zero PCM from initialized rings, both output channels, stop/restart,
teardown/reinitialization, and lifetime/bounds/clock failures. The sample-count
check uses 6144 EE ticks per 48 kHz frame. The public test contains only synthetic
control bytes; all retail IRX/images/generated functions stay private.

Still unqualified: nonzero source-stream input through the real queue commit
path, pause/stop/refill continuity with music, live DAC timing and production
save-state/legacy handoff. Do not label silence qualification as a complete
native audio replacement.
