# Lossless producer API boundary

`native_lossless_stream.hpp` now forward-declares the CRI `Session` instead of
including its SIF/compiled-IRX implementation headers. The stream implementation
and both session-constructing test consumers include that dependency explicitly. The
existing `GameMusicControl` consumer can therefore use the producer contract
without importing guest memory or SIF runtime definitions.

The entire stream class body and all method bodies remain unchanged: layout,
state machine, source identity, revision/token checks, backpressure, pause/stop
behavior and buffer sizing are preserved. A forward declaration grants no
transport ownership, starts nothing and does not replace the real session.
Callers using Session methods or constructing it must include its header directly.
The stream and control binding still require one serialized producer owner and
valid source/session lifetimes. This is not a generic audio-device API.

The header test compiles the actual control consumer with poisoned Session/SIF/
CPU headers and checks signatures, exact body hashes and compiled layout parity
against the previous dependency form. Reintroducing the old
transitive include must fail the poison control. The existing actual-IRX stream
lifecycle regression and the current production scheduling regression separately
check runtime integration, not only
header declarations. No new file needs staging; existing consumer paths and
compile targets are unchanged. No game build, automatic ownership takeover or
live playback qualification is claimed.

This extraction is based on the current PcmSource/StereoSourceBlock producer.
Those source-abstraction and prepared-block semantics are retained, not reverted
to the earlier catalog-only producer. The parity baseline is that current code.
