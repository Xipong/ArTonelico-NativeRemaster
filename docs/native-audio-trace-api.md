# CPU-independent passive audio API

`at1_audio_trace.hpp` contains the existing passive snapshots, probe type, bounded
trace records and function declarations. The declaration block is byte-identical
to the previous adapter header: field order, types, defaults, namespace, symbols
and function signatures are unchanged. `Cpu` is only forward-declared for the
observer signature; clients inspecting clock snapshots need no CPU layout.

The legacy `at1_native_music.hpp` includes this header and continues to expose
all prior declarations. The actual host window clock adapter now includes the
passive header directly. Its implementation is unchanged. The bootstrap/system
consumers still use the full adapter for their mixed lifecycle/hook operations.
The catalog provider continues to use the separate replacement contract.

A nominal SoundPipe source position is still not an audible DAC clock or a game
cue cursor. This split introduces no timing, PCM, playback, owner, or format
change. It does not claim the entire host window is independent of guest state:
only its audio clock API boundary has been separated.

Tests check the exact declaration-block hash and canonical/runtime mirrors, then
compile the real window clock adapter with poisoned CPU, legacy adapter and
replacement-contract headers. The existing SoundPipe fixture checks absent pipe,
frame accounting, flush discontinuity and concurrent callback statistics under
UBSan. No game build or live output claim is made.

The new header is required by staging, source packages and instrumentation receipt
hashes. Original assets remain the private reference/fallback. No ISO rebuilding
or duplicate resource-loading layer is introduced.
