# Lossless producer source revocation

A `Session::request_stop_source()` revokes its producer lease immediately, even
when the original start or volume ACK is still pending. `source_lease_active`
queries that state without advancing the clock, dispatching RPC or reading files.
The existing strict stereo refill guard uses the same predicate.

`LosslessStream` now observes external revocation before reading another chunk,
refilling, or issuing controls. It enters `LostLease`, preserves its submitted
frame count and leaves the original stop/ACK sequence to the session owner. It
does not stop a replacement source or claim completion of someone else's stop.
A stop initiated through `LosslessStream::stop()` still follows the existing
`Stopping` to `Complete` path; that owned shutdown may retain the token while
waiting for the original ACK.

The private actual-IRX test covers external stop during start, playing and pending
volume ACK. All three must detach without another native call or cursor movement;
repeated pump/pause/volume/stop remain inert. Existing whole-file short/tail/FLAC,
loop, pause/resume, catalog-revision and reset tests run in the same executable.
This is serialized lifecycle ownership, not concurrent access support. No global
SIF registration, game cue attribution, device takeover or automatic HD playback
is added. Original fallback and the experimental game-loop opt-in are unchanged.
