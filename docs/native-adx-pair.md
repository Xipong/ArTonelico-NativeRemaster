# Native ADX blocks and sample pairs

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

The producer receipt is `at1-audio-native-block-v4` with 27 hooks. Build and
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

The mono block consumer at `0x003BFE58` now uses typed header, coefficients,
history and decoded-block values for the complete 18-byte / 32-sample block.
It decodes the big-endian header, derives `scale=((header xor seed)&8191)+1`,
advances `seed=(seed*multiplier+increment)&32767`, computes all 32 PCM samples
and returns exact scratch registers, history, HI/LO and cycle cost.

Admission requires at least 808 cycles: 24 header cycles plus 16 pairs at
43 base cycles and at most 6 clipping cycles each. Consequently no original
inner backedge could preempt. Lower budgets retain the original scheduler
path (including the existing pair shortcut). End markers, aliases between
input/output/seed, unsupported registers, watches and modified code/table
fall back without mutations. The synthetic continuation is immediately before
the untouched original outer block counter/backedge and history writeback.

`tests/test_native_adx_block.py` compares the actual original and instrumented
source across 546 cases, including consecutive block history/seed handoff,
header/seed boundaries, low budgets, terminal markers and transactional refusal.
It also requires wrong-cycle and source-drift mutations to fail.

These kernels do **not** replace stereo block framing, ADXT transport or
SPU/output path. It does not establish audible quality, pause/stop/seek or
save-load synchronization in the running game. Those still require full
streaming assets and a live acceptance pass. It does not promise a measured
performance improvement; runtime safety checks remain deliberately strict.
