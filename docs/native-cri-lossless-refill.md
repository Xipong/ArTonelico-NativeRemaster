# Bounded file-backed refill for the native CRI session

`Session::refill_lossless_pcm(token, catalog, key, frame_offset)` complements
the existing single-fill `begin_lossless_pcm`. It decodes exactly 256 stereo
frames on the serialized producer thread and delegates to the existing original
native queue reservation/commit protocol. It does not introduce another clock,
transport owner, callback file reader or independently running player.

- The explicit source lease is checked before file I/O. Stale, inactive, stopped,
  non-stereo or unavailable sessions reject with the existing logic error.
- Missing identity, EOF or source-read failure returns false before any session
  command is dispatched. A successful catalog read does not imply queue space.
- Backpressure returns false through the existing stereo refill path. Both
  channels are reserved/committed together; partial reservations are returned.
- The caller advances `frame_offset` only after true. There is no hidden cursor
  to advance on retries, and the API does not guess an archive/member identity.
- Sources may be PCM16 or PCM24 accepted by the catalog; delivery and the native
  CRI mixer remain PCM16. Gain behavior is unchanged, not bit-perfect unity.

The private original IRX acceptance now reads a longer authored WAV through
this API across 96 accepted refills (12 source-ring wraps). It checks actual
backpressure, uninterrupted stereo frame order and count, native mixer gain,
and unique amplitude tags on every 256-frame chunk (swapping adjacent refill
offsets must fail the PCM reference),
EOF/missing-source rejection without command dispatch, and stale/stopping lease
rejection. Existing start/stop, mono/stereo, volume and pause tests remain in the
same suite. The gain reference uses separate signed floors for input 32767,
core-0 master 32766, and core-1 master 32766. The admitted original module's
0x10004c..0x100078 initialization writes 0x3fff to both master pairs;
0x105bb4..0x105bec writes 0x7fff to input gains. Native LibSd maps these to
Mixer input and master controls; fixed master settings double to level 32766.
Thus chunk amplitudes crossing 16384 are checked without assuming a constant
three-unit attenuation. No original module bytes or generated module source are committed.

Run `test_native_cri_session.py` with private `AT1_MODULES_FP`. Missing modules
skip the actual IRX portion explicitly; the owned-service test is independent.
This compiles a small acceptance executable, not a game build.

## Integration boundary

The application runtime does not yet call this file producer automatically.
Its current consumer is the source-bound native-session acceptance fixture.
The session executes actual admitted native CRI module calls, but does not
register a replacement global SIF server or establish which live AFS cue owns
which IOP/ADMA contribution. This API is not by itself long-running live game
playback, device qualification or proof of seamless HD loop ownership. Those
handoff and save/load contracts still gate any automatic takeover. Existing
game replacement fallback and default-off loop policy are unchanged.

## Scheduling results

`try_refill_lossless_pcm` returns `Accepted`, `Backpressure`, `MissingSource`,
`EndOfSource`, `PartialTail`, or `ReadFailure`. The existing bool API is retained
and returns true only for `Accepted`. Only `Backpressure` identifies a queue-full
retry. `EndOfSource` means a non-looping logical offset at or beyond the declared
end; `PartialTail` means fewer than 256 frames remain. Neither silently pads,
drops the tail, stops a session, or advances an offset. The lifecycle owner must
choose its qualified completion/fallback policy. Looping catalog entries retain
the catalog's explicit loop mapping rather than receiving a false EOF at file end.
A metadata success does not prove the subsequent read; a missing/changed file is
`ReadFailure`, not backpressure. Stale/stopped leases still throw before metadata
or I/O. All operations retain the single serialized owner contract.

The actual IRX test distinguishes successful commits and real backpressure on all
96 refills, and checks missing identity, exact/beyond EOF, one-frame tail and a
file removed after catalog registration without dispatching native commands.
