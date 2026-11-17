# Loop mapping value contract

`at1_audio_loop_contract.hpp` exposes the unchanged `LoopCapture`, `LoopMapPhase`,
`LoopMapping` and `LoopMapper` value declarations without guest CPU or memory
headers. The legacy adapter reexports them, preserving field order, defaults,
method signatures, namespace and callers. The existing mapper regression now
includes this contract directly.

The pure `consume` implementation remains in the same compiled adapter and is
unchanged. Capture configuration, owner tracking, bounded event storage, guest
snapshot reads and replacement bindings have not moved or been shared. Each
replacement binding and each diagnostic owner still has its own mapper instance.
A mapping candidate remains insufficient authorization to publish PCM: exact
source binding, transactional bounds and the separate opt-in consumer are still
required. No loop threshold, state transition, activation default or fallback
behavior changes in this refactor.

The tests hash the old declaration block and actual pure mapper implementation,
compile the existing mapper regression with poisoned guest/provider headers,
and require a discontinuity-rejection mutant to fail. Existing whole-adapter
regressions still exercise the original compiled implementation. Staging and
receipt inventories include the new header. These are bounded code checks, not
live loop or hardware playback qualification; no game assets are included.
