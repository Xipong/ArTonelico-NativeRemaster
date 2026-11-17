# Native music sources

`native_music_source.hpp` is the source boundary for PCM replacements and native
stream producers. `PcmSource` supplies a track description, a monotonic revision
and a bounded read of planar PCM16 stereo at 48 kHz. It has no dependency on
files, CRI, guest CPU state, an audio device or a clock.

`LosslessMusicCatalog` implements this interface for the existing WAV/FLAC packs.
`LosslessStream` consumes the interface directly, so another native source can
use the existing queue, pause, gain, stop and lifecycle code. The existing
catalog constructor call remains valid through the base-class reference.

The source owns the mapping from absolute playback frames to its original
intro/loop coordinates. The consumer owns progress and publishes only accepted
PCM. A source revision change revokes its current cue; it never means continue
at the same offset in unrelated bytes. Source and consumer share one serialized
producer thread and the source must outlive the consumer.

This is a source replacement seam, not a second audio player or a new clock.
The native stream still needs its qualified CRI session; the ordinary game
replacement path retains its original ADX/control/transport ownership.

## Existing game hook

`GamePcmReplacement` connects any `PcmSource` to `at1_audio_contract.hpp`.
The shipped `configure_game_lossless` path uses this same adapter with the
WAV/FLAC catalog. It checks archive/member, stereo rate, exact source duration
and original loop bounds before a source can supply replacement PCM. Loops keep
their existing explicit opt-in. The retail hook still authenticates the game
handle, parser, decode job and frame offset and alone commits staged samples.

The adapter captures a source revision when it is constructed. Replacing source
metadata/content, including a change during a read, rejects further use of that
binding. Exceptions and malformed frame spans also reject the replacement,
preserving the game's original decoded PCM through the existing staging rule.
Native extensions register `GamePcmReplacement::callback` with its object as the
context and unregister before destroying either the adapter or its source.

`test_native_music_source.py` executes this adapter with a non-file source,
including opposite-phase stereo, loop mapping, read errors and mid-read source
revocation. The existing game-catalog fixture exercises the normal WAV consumer.

## Producer backpressure

`StereoSourceBlock` holds one prepared stereo block until the CRI queue accepts
both channels. `LosslessStream::pump` now reuses that block when a full queue
refuses publication, instead of rereading and decoding the same 256 frames on
every producer tick. Pause retains a pending block; stop, lost ownership and
source revision changes discard it. The cursor advances only after acceptance.

Preparation uses fixed storage, validates the source revision before and after
the read and exposes no samples after a failed or throwing read. A finite tail
has explicit zero padding; the submitted source-frame count excludes padding.
The begin operation also pins its revision before taking the metadata snapshot,
so source edits cannot combine an old description with new samples.

The bounded-block fixture checks that 1,000 retries perform exactly one source
read, and checks stereo ordering, finite tails, decoder failure and revocation
with ASan/UBSan. This test covers producer staging, not an audible device clock
or gameplay; the existing optional CRI stream test still requires `modules.fp`.

The companion scheduler fixture links the production `LosslessStream` to a
deterministic transport double. It checks refused-start cleanup, unchanged
cursor during queue retries/pause, source revocation, read failure and finite
EOF. The double is only a scheduling test; it does not replace the retail CRI
qualification fixture. Every new begin rereads its first block even after a
previous native start threw, rather than reusing that abandoned attempt.
