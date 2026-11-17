# Audio adapter module ownership

This is a PC-native adapter refactor, not a PS2 compatibility requirement.
Original data remains a reference and fallback; editable PCM packs are consumed
through the CPU-independent provider contract. There is no second resource layer,
ISO writer, player, thread, or SIF owner in these modules.

| Module | Responsibility | Mutable state |
|---|---|---|
| `at1_audio_contract.hpp` | Borrowed synchronous provider API | None |
| `at1_audio_guest_read.inc` | Checked RAM-only word access | None |
| `at1_audio_trace.inc` | Passive bounded capture and export | Trace events, counters, sampling, clock probe |
| `at1_audio_replacement.inc` | Exact source lifecycle, provider admission, staged PCM commit/fallback | Provider/context, four bindings, staging buffers, replacement counters |
| `at1_audio_loop.inc` | Source-sequence mapper and independent bounded diagnostics | Per-instance mapper fields; separate diagnostic owners/records/counters |
| `at1_audio_adx.inc` | Guarded existing pair/block accelerators | Original decoder logic, no persistent queue owner |
| `at1_native_music.cpp` | Single compiled composition | No new shared owner |

The loop mapper operates on supplied snapshots and its own instance. Replacement
bindings own their mapper instances; diagnostic owners own different instances.
Neither reads the other's mutable state. The mapper and loop diagnostics stay
in one private fragment because they share the same source-event constants.

The replacement fragment is included inside the original namespace after checked
reads and tracing. The loop fragment retains its original namespace wrapper at
the original end of the translation unit. Inclusion order, static storage,
public symbols, original hook sites and invocation order are unchanged. Fragments
are not compiled separately and are not intended as consumer-facing headers.

Both extractions are byte-preserving. The migration test expands the fragments
and reconstructs the entire original adapter hash, including the prior trace
extraction. ADX negative tests expand the reviewed fragments and require exactly
one changed target; their separate RED controls remain mandatory. The existing
transactional replacement, loop mapper, passive capture and diagnostic
checks still run without a game build. No live playback qualification is implied.

Both fragments are tracked in canonical/runtime mirrors, staged source inventory,
instrumentation adapter hashes and build/package receipt validation. They must
not be omitted from a source package. Old receipts must be regenerated.
