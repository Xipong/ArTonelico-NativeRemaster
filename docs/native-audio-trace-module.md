# Passive trace module extraction

`at1_native_music.cpp` remains the single compiled adapter and existing hook
entry point. Its passive trace storage, capture/coalescing and JSON export now
live in `at1_audio_trace.inc`. The RAM-only checked word read shared by trace
and replacement lives in `at1_audio_guest_read.inc`, included first.

These are private implementation fragments, not separately compiled libraries,
public headers, independent players, or new thread/queue owners. Keeping one
translation unit preserves the existing static state and initialization model.
The trace module owns only its events, sampling state, counters and clock probe;
it does not contain replacement bindings, loop owners, or decoder functions.

Replacement, ADX acceleration and loop handling retain their behavior in private
modules composed by the same adapter. Hook addresses, call sites and order are
unchanged. ADX differential tests explicitly expand the reviewed fragments before
mutating one cycle/history target; missing or duplicate targets are rejected.
See `native-audio-adx-module.md` for the migrated independent RED controls.

The migration regression reconstructs the entire approved pre-refactor cpp
byte-for-byte from the moved code. Existing portable trace tests exercise nine
capture modes with plain and UBSan builds; replacement tests cover staged commit
and original fallback. No game build or live playback qualification is claimed.

Both fragments have identical runtime include mirrors and are required by source
staging, package inventory, source completeness and instrumentation receipt hashes.
They are located under the existing runtime include search path, but are private
implementation, not API. Missing or changed fragments invalidate old receipts.
