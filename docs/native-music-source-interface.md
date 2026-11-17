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
