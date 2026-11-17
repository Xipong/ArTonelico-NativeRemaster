# Keep IPU movies outside gameplay picture holds

Imported from MIT-licensed ps2-native-recomp commit
[3b2b2957bfe2ae6efbe8981ae71be33da6cd4424](https://github.com/exoteric33/ps2-native-recomp/commit/3b2b2957bfe2ae6efbe8981ae71be33da6cd4424).
Upstream copyright and MIT terms remain in `upstream/runtime/LICENSE`.

When picture pacing is explicitly enabled (`PS2_PACE` / `pace`), applying the same
extra refresh hold to an IPU movie can slow its playback. The kernel now observes
decoder command activity once per refresh and suppresses new picture holds for
four refreshes after activity. Gameplay pacing resumes after that grace period.
This accommodates movie decoder work submitted every two or three refreshes.

The Ar tonelico default pace is NOT changed. This is not monitor-refresh animation
interpolation, nor a change to audio pitch, game ticks, or movie decoding. With
pacing off the activity query is skipped unless display tracing is requested.
IPU use is an activity heuristic, not a semantic movie detector: any game issuing
these IPU commands receives the same short grace interval while pacing is on.

Adaptation beyond upstream: reset/load clears the transient film deadline and
samples the current decoder count, so loading an older frame cannot retain a
future host deadline. No save-state fields or version are added.

Validation: `python tests/test_ipu_film_pace.py` runs 31 synthetic C++ assertions
including off/normal/slow gameplay, movie start/end, sparse decoder submissions,
and exact grace expiry, plus a production wiring/load-reset check. GCC and Clang
pass. Full game playback and end-to-end audio/video synchronization are not tested.
