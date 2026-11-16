# Native ADX mono and stereo sample pairs

The audio transform now replaces the retail mono decoder recurrence at
`0x003BFEB8` through `0x003BFF68` with a guarded C++ kernel. This is a real
generated-code consumer, not a standalone decoder or a second audio player.
The original second sample store, loop backedge, preemption, block framing,
ADXT transport, buffers and sound output remain in charge.

The instrumenter pins the retail ELF and the exact generated block. Runtime
guards check instruction bytes, the nibble table, RAM destinations, scale,
coefficients, histories, architectural constants and budget. Watchpoints,
modified code/table and unsupported state take the untouched original block.
The shortcut preserves all CPU registers, both HI/LO pipelines, guest RAM and
the original cycle charge; arithmetic wrapping is explicit rather than C++ UB.

`tests/test_native_adx_pair.py` compiles the actual generated source as its
reference, compares the complete CPU and 32 MiB RAM for 1,307 cases, exercises
30 loop preemptions and transactional fallbacks, and checks that a wrong cycle
charge and modified source are rejected. Set `AT1_GENERATED` to an untouched
generated directory and `AT1_ELF` to the matching retail ELF. Set
`AT1_ADX_SANITIZE=1` for UBSan. No proprietary input belongs in the repository.

The producer receipt is `at1-audio-native-pair-v3` with 26 hooks. Build and
package validators require that receipt, preventing a stale passive producer
from masquerading as this integration.

The stereo path additionally replaces `0x003C04E8` through `0x003C0658`,
selected by the real decoder call at `0x003AC228` to `0x003C06D8`, then
`0x003C0390`. It keeps independent channel histories and scales and the
original tail stores and backedge. The alternative stereo-to-mono mixer
(`0x003BFFC8`) is intentionally unchanged.

`tests/test_native_adx_stereo.py` adds 2,587 actual-source differential cases
covering both channel bytes, random independent channels, scale/history
extremes, aliased output/input buffers, clipping, preemption, transactional
fallback and a wrong-cycle mutation. It uses the same input environment
variables and optional UBSan setting.

These kernels do **not** replace full block framing, ADXT transport or
SPU/output path. It does not establish audible quality, pause/stop/seek or
save-load synchronization in the running game. Those still require full
streaming assets and a live acceptance pass. It does not promise a measured
performance improvement; runtime safety checks remain deliberately strict.
