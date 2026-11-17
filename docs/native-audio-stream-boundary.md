# Native audio: decode-job boundary and remaining transport evidence

This is an integration checkpoint, not a new playback owner. Mono/stereo block
kernels already run inside the real generated decoder. The next subsystem
boundary is the decode job and its producer/consumer lifetime, not another
isolated arithmetic loop.

## Verified retail job contract

Pinned retail ELF: `2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
The actual generated caller is `0x003AC180`; its scheduler at `0x003AC278`
walks 16 slots at a 60-byte stride and calls active jobs. The job fields read by
this consumer are:

| Offset | Meaning at this boundary |
| --- | --- |
| +12 | phase: 0 idle, 1 armed, 2 decoding, 3 complete |
| +16 | returned encoded-channel-block count, not PCM frames or audible samples |
| +20 | channel selection: 1 mono, other values take the stereo branch |
| +24 / +28 | encoded input pointer / requested encoded-channel-block count |
| +32 / +36 | channel PCM destinations |
| +40 / +44 | two signed 16-bit history values per channel |
| +48 / +50 | signed 16-bit predictor coefficients |
| +52 / +54 / +56 | seed / multiplier / increment |

The validated acceptance uses channel selections 1 and 2 only. The input
setters at `0x003AC078` and `0x003AC0A8` accept new pointers/count only while
idle. `0x003AC108` arms an idle job and resets its completed count. The consumer
promotes phase 1 to 2, dispatches mono (`0x003BFDE8`) or stereo
(`0x003C06D8` -> `0x003C0390`), records its return value and marks phase 3.
`0x003AC150` acknowledges completion by returning phase 3 to 0.

Stereo processes pairs of channel blocks. An odd returned count invokes the
real error leaf `0x003AC170`, which sets the guest flag at `0x008E1100`.
The global at `0x008FB3E4` selects a separate stereo-to-mono route. That route
is intentionally outside this acceptance and retains the original path.

## Actual-caller acceptance

`tests/test_native_adx_job.py` extracts the original and instrumented caller
and callee bodies from actual generated units. Their original source hashes
are pinned. No hand-authored decoder or transport spy substitutes for the
mono/stereo callees. It compares the full CPU and 32 MiB guest RAM, including
stack spills, job phase/count, histories, seed and PCM.

The 230 scenarios cover five phases, mono/stereo, seven counts, early/late end
markers, odd stereo counts and low-budget preemption. They exercise both
native block consumers and the original fallback paths. A wrong second-channel
seed handoff must fail at this complete job boundary. Run with `AT1_GENERATED`,
`AT1_ELF` and optionally `AT1_ADX_SANITIZE=1`, as for the block tests.

The bounded harness does not run the whole game, AFS reader, mixer, sound
hardware or save/load. It compares behavior up to the actual unwind when a
low-budget scenario preempts; it does not emulate the full scheduler's resume.

## Why transport is not switched yet

The separate `iop::native_adx::Decoder` is a narrow unencrypted encoding-3,
version-4, 18-byte, 4-bit, 48 kHz stereo decoder. It does not own the guest
queue, gain, resampling, DMA or status machine. Routing its output independently
would risk playing the same cue twice and breaking clock/save-state behavior.
The real job boundary above also carries seed state and separate channel PCM
buffers; it is not interchangeable with the standalone interleaved renderer.

Existing ADXT/SoundPipe diagnostics correlate commands and host-pipe counters,
but SoundPipe position is not a per-cue audible clock. A decoded job is not
proof that a particular driver queue consumed that PCM. Start/stop/pause and
save/load therefore remain owned by the compatible original transport.

## Smallest useful next inputs

1. **One complete original looping ADX member**, including its original header,
   intro and loop-end data, plus its AFS archive identity, ordinal, member offset,
   byte length and hash. The existing asset acceptance selects STREAM ordinal
   17 and enforces an 8 MiB member limit. That is a candidate, not a substitute
   for verifying the supplied member. The AFS index/name entry is enough for
   identity; a full multi-gigabyte disc image is not necessary for this step.
2. **A controlled live capture from a known build and save/scene**, covering cue
   start, a music change, a real pause/resume if invoked, stop, and save/load.
   Existing `AT1_NATIVE_MUSIC_TRACE=1` provides ADXT state and EE/pipe clocks;
   `tools/summarize_music_trace.py` reports missing calls rather than inventing
   coverage. Trace files are local and are never uploaded automatically.
3. **Per-job-to-driver correlation**, before changing output ownership: a bounded
   read-only probe must associate the actual job submission/completion, member
   identity, input/PCM hashes and queue ownership with those command/clock
   events. The current ADXT trace alone does not contain this proof. This probe
   is an implementation prerequisite, not a request for someone to manually
   fabricate memory snapshots. Prefer hashes/counts over exporting PCM.

At this checkpoint the workspace has the retail ELF and generated source, but
no accessible AFS/ADX member or live game trace. The tests use bounded invented
compressed bytes against the real generated decoder, not an original song.
The next useful implementation is that bounded job/queue correlation and a
native stream adapter with explicit ownership/state restoration, followed by
original-asset and live acceptance. It must not disable the compatible path
until those checks establish cue, timing and save/load behavior.
