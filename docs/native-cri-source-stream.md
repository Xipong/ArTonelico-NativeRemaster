# Owned native CRI mono source path

The source boundary here accepts planar signed16 little-endian PCM, **not ADX
frames**. Equal 48 kHz input/output reaches the original CRI resampler copy path.
Connecting the game's ADX producers, stereo/refill and production audio ownership
remains separate work. No device or global SIF endpoint is replaced by this API.

## Actual protocol

After output RPC `0x40c`, RPC `0x40a` configures one owned 1024-byte mono scratch
slot. Ordering matters: the first output initialization clears scratch metadata.
RPC `0x420` constructs a circular source queue over an owned allocation. RPC
`0x426 {queue,0,maxBytes}` acquires a free span and returns **two** words, pointer
and byte count. The wrapper checks the complete returned interval before writing
samples, then RPC `0x428 {queue,1,pointer,bytes}` publishes ready PCM.
RPC `0x429 {queue,1}` reports remaining ready bytes.

RPC `0x408 {1,0,queue,0}` creates the real mono stream. RPC2 opens command
transport slot1 using a 2176-byte owned native buffer and an exclusive bounded
EE status lease. Its payload is 2112 bytes plus a 64-byte tail. A single-entry
packet uses count1, opcode0 and the admitted stream handle. The tail sequence
is published last. The host's real pump consumes the command, increments the
sequence and copies the status back to EE. The wrapper waits for this exact
acknowledgement via subsequent explicit clock advances, not a fabricated timer.

**Opcode8=1 is not playback enable:** it activates source drain/discard in the
original stream updater. This path deliberately sends no such command.

Stop uses a single opcode1 packet and waits for its acknowledgement before
RPC `0x409` destroys the stream, `0x423` destroys the source queue, and RPC3
closes transport. Native source/transport allocations are released only after
those operations. The scratch pool remains owned until output shutdown, after
its native references have been released. Reset discards the whole host on a
partial failure instead of freeing buffers beneath native callbacks.

## Typed API and ownership

`begin_mono_pcm(samples,status_ee)` accepts one bounded fill of mono 48 kHz PCM:
256-sample quanta, at most 2048 samples. All native handles remain private.
The caller leases an aligned 2176-byte EE status span exclusively until stop
acknowledgement or reset; its stale contents are cleared at admission. An active
source cannot coexist with the generic qualification transports, and a second
source is rejected before any native mutation.

State progresses `Idle → AwaitingStart → Playing → AwaitingStop → Idle`.
`request_stop_mono()` during `AwaitingStart` queues the stop intent until the start
acknowledgement. `advance_outputs()` and `take_pcm()` both service acknowledgements
using the caller's monotonic EE clock. `queued_mono_bytes()` returns native ready
bytes, not a guessed playback position or DAC-completion estimate. Output shutdown
is rejected while a source still owns its transport. The raw SIF callback still
accepts only control0/1; callers cannot smuggle arbitrary pointers or packets
through it.

## Evidence and limits

The private proof used only public RPCs, owned buffers and the actual queue
acquire/commit interface. It did not edit private object fields, synthesize
vtables or fill an output ring directly. Two deterministic UBSan runs yielded
9088 mixed frames, 4096 nonzero interleaved samples from a 2048-sample synthetic
mono signal, zero source bytes remaining and successful native teardown.

The integrated Session regression covers the same nonzero path, invalid
geometry/bounds, duplicate source admission, stop acknowledgement, reopen,
cancel-before-start-ack and reset with active native work. Retail IRX, images
and generated source remain private fixtures. Waveform equality, stereo routing,
continuous refill/wrap, pause behavior and real game music/DAC synchronization
are not claimed by this qualification.

## Stereo and explicit lossless file source

`begin_stereo_pcm` feeds separate planar native queues from one interleaved
PCM16/48k source cursor. Both queues are acquired and filled before stream start.
The CRI constructor centers both inputs by default: the producer must submit
actual command opcode 9 with pan -15/+15 before opcode 0. Without those commands,
anti-phase content cancels. Tests now exercise anti-phase 2048/256-frame cues,
left-only and right-only cues, cancellation, reopen and reset through the pinned
native module. Exact ordered output has no channel crossfeed or shift. The native
integer mixer changes +12000 to +11997, while -12000 remains -12000: this is not
bit-perfect playback or a certified Dolby decoder.

`begin_lossless_pcm(catalog, key, frame_offset, frames, status_ee)` connects the
[lossless catalog](native-lossless-music-source.md) to that same actual consumer.
It reads the complete block before native state mutation, interleaves unchanged
L/R pairs and uses the existing owned queues, start/stop acknowledgements and
clock. Missing ID, finite EOF or I/O failure returns false without native calls,
allowing the caller's original PCM path. The actual-module test loads a synthetic
manifest/WAV and compares all output samples, not just source unit tests.

This is explicit opt-in, producer-thread, bounded 256..2048-frame submission,
not automatic whole-track game replacement. It does not attach an audio device,
register another SIF server, infer identity from a handle, advance a replacement
clock, or overwrite the original game decoder. No game assets are shipped.
The source accepts only PCM16 stereo48k; FLAC/24-bit/high-rate output, production track binding and save-state integration remain open.

In particular, StartAfs does not prove a zero decoder sample counter. Automatic
mid-track replacement is disabled until fresh-start/loop position is established.
The existing runtime remains the production fallback.

## Transactional stereo streaming

`refill_stereo_pcm(source_token, interleaved256frames)` supports continuous source
publication. It executes only the pinned CRI queue handlers 426..429 inside a
bounded host safe point: reserve both channels, roll back short reservations with
427, write owned buffers, then publish both with 428. Native scheduler/callbacks
cannot run between the two publications. The native instruction/import whitelist
excludes waits and unrelated RPCs. An exception poisons the host until reset;
there is no flush of a partly published pair. Stale source tokens fail before
mutation. The token is scoped to its original Session object.

Actual IRX qualification covers 96 refills, 26624 contiguous stereo frames,
299 backpressure outcomes, exact sample order, rollback/reacquire, nesting,
partial-publication failure and recovery by reset. This does not replace the
production game's RPC owner.

`LosslessStream` now connects a complete catalog track to that consumer, with
256-frame bounded refills and a source cursor advanced only on accepted writes.
A single cursor drives both channels and source loops. Finite tails are padded
with silence only after the last real frame, then the source queues drain before
stop; output-ring tail is not cleared. The caller still supplies the actual
clock and takes output. No busy waits, device callback I/O or fabricated clock.
Catalog revision changes stop the owned source rather than silently switching
assets. Midstream file failure is explicit, not a guessed original-ADX resume.

Actual-module synthetic WAV tests cover complete 1-, 255- and 13213-frame files,
exact output without interior silence gaps, an intro followed by a 191-frame
loop, explicit stop, catalog invalidation and reset. Loop coordinates describe
the replacement source; they are not claimed to match any retail ADX or album
edit. Live listening/loop alignment and production device takeover remain open.

The opt-in [game decoder replacement provider](native-lossless-game.md) is now a
separate, narrow production consumer for witnessed nonloop tracks. It preserves
the original transport; it does **not** connect this experimental CRI session as
a replacement global server or claim whole-game native transport completion.

## Acknowledged native source gain

`Session::set_source_volume(source_token(), volume)` submits a real slot-1
opcode 5 packet, with the original native integer scale **0..255**. This is not
a dB value or a host-side multiply. Both subchannels receive the same gain, using
their existing hard-left/hard-right pan. Source buffers and their frame cursor
are unchanged. The qualified module routes opcode 5 through +2998 and +27e4 to
the native mixer coefficients. Values outside the range and stale leases fail
before native mutation.

The method returns false while start/control acknowledgement is pending;
a stop-requested lease rejects new gain commands. It never overwrites an
outstanding packet. An accepted request enters
`AwaitingControl`, and the existing exact sequence acknowledgement returns it to
`Playing`. Source refills remain valid during the control wait. A requested stop
is deferred until the control acknowledgement, then uses the ordinary stop
handshake. Reset invalidates the source lease. There is no device-thread call,
no synthetic time advance and no second stream clock.

This is control of the experimental, explicitly owned native session. It does
not hook game volume producers into a second music output. Audible gain changes
can lag the command acknowledgement because already mixed frames remain in the
native output buffers. Silence from gain zero is not pause: source consumption
continues. Neither opcode 8 nor muting an entire ADMA core is used as pause.

Actual pinned-module UBSan tests exercise gain 0, 128 and 255 while continuously
refilling anti-phase stereo. Settled peaks are 0, 5997 and 11997 for input +12000;
each setting checks 2048 output frames. Tests also cover start/control backpressure,
invalid values, stale leases, refills during control and stop deferred behind gain.
These are headless synthetic controls, not captured game fade semantics or device
latency qualification. The separate pause gate is qualified below.

## Native pause/resume gate

`Session::set_source_paused(token, true/false)` now uses the original slot-1
opcode 2 with operand 0/1. The pinned EE chain is `3A96B0 -> 3A96F0 -> 3A0D80 ->
3B8BD0`: it changes the stream's requested run byte at +80. The producer at
`3B7B78`/`3B7DAC` emits opcode 2 and copies the emitted requested byte to +81 (this is
not the transport acknowledgement). In the original module, operand 0 invokes +26DC/+6290; operand 1 invokes
+265C/+6234. This gates this source, not a global output, and does not destroy or
recreate its queue ownership. It is distinct from volume zero, route selection,
source-rate opcode 4 and discard-processing opcode 8.

Only one control packet may be outstanding. `AwaitingControl` resolves to
`Paused` or `Playing` after the exact original acknowledgement. A redundant
settled pause/resume is a no-op; commands during another pending control return
false. Stop waits behind a pending pause/resume; gain updates while paused retain
`Paused`. Refill can fill free queue capacity during pause, then applies ordinary
backpressure. All operations stay on the existing serialized producer owner.

**Acknowledged pause is not an instantaneous device mute.** Already mixed output
frames drain before silence. On resume the original worker resets its local
resampler counters; callers must not treat them as an absolute playback timeline.
The equal-rate 48-kHz stereo source queue remains authoritative. No new game-time,
loop or output-device takeover is enabled by this API.

Actual pinned-module UBSan regression covers four pause timings, retained
nonempty L/R queues, sustained pause silence after output drain, gain while
paused, resume without missing/duplicated source frames, and stop serialized
behind pause. Each case checks all 2048 distinct stereo frames in original order.
The full source/session regression also retains continuous refill, stale leases,
stop/reset and gain tests. These results qualify this isolated Session's
48-kHz equal-rate gate, not the complete EE game clock adjustment or live music
bus attribution.

## Whole-file consumer controls

`LosslessStream::set_paused(bool)` and `set_volume(0..255)` now control the same
owned Session source used by its WAV/FLAC refill loop. They do not start a second
player. Both are serialized producer-thread calls; false means the stream is
unavailable or a start/control acknowledgement is still pending. Retry at a later
producer tick, not in a busy wait or on the audio device callback. Invalid gain
values still fail rather than being silently clamped.

After an accepted pause request, `pump()` performs no further file reads or
source cursor advances. Already accepted native queue/output data can drain until
the run gate takes effect. The catalog revision and Session lease are still
checked while paused, so asset replacement/reset cannot leave an apparently valid
stale stream. Gain can be changed during pause; resume waits for its ACK before
opening the run gate. `pause_requested()` describes the accepted request, not
instantaneous device silence. Stop remains valid during pause/pending control.

The same absolute replacement cursor resumes finite assets and source-defined
intro/loops. These coordinates are not automatically assigned to original game
ADX loops. The production EE nonloop replacement provider remains separate and
continues using the original transport and fallback. This integration completes
the whole-file native consumer's controls; it is not a claim that a new player is
already the game's default sound engine or that live music-bus takeover is proven.

Actual-module whole-file regression verifies 1/255-frame WAV tails, a 13213-frame
source (FLAC when the available fixture encoder is installed), and an explicit
191-frame source loop. Finite and loop sources exercise pause, gain-ACK ordering,
resume, stopped refills/cursor, retained stereo order and stop during pending
pause. Catalog invalidation and Session reset are also checked while pause is
pending. Missing assets and unsupported bindings continue to leave the separate
original game path in place; a midstream experimental-source failure stops only
that source rather than inventing an original-ADX resume point.
