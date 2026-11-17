# Native memory-library consumer

The resource production instrumenter now routes the nonterminal 32-byte loop
of retail `memset` (entry `0x3d5b7c`, loop `0x3d5bb8`) to host `std::memset`.
The original ELF has 200 direct JAL callers. One concrete UI caller at
`0x13385c` clears 256 bytes on its stack; an aligned stack admits seven native
blocks and leaves the final block to original AOT. This is a real game-library
replacement, not a DMA/emulator throughput change.

The instrumenter pins the whole leaf's ELF and generated AOT hashes, the unique
loop label and three UI caller instructions. Runtime guards require unchanged
loop instructions, a repeated-byte 128-bit fill value, aligned canonical RAM,
no watches and no low-memory/code destination (below `0x3e6d30`). Each batch is
bounded by remaining length, instruction budget and 256 blocks. The last block,
small fills, unaligned fills and tails remain on original AOT. No new yield,
allocation or persistent host state is introduced. Canonical RAM stores have
no separate invalidation callback; watch-enabled stores deliberately fall back.

All EE register lanes, memory and budget are preserved at the next original
boundary. `tests/test_native_memory.py` executes the actual production transform
and compares original/transformed AOT CPU plus the entire RAM at each yield and
return. Tests cover alignments, lengths, varied byte values through random signed
fill arguments, RAM end, tiny budgets and atomic guard refusals. A wrong-budget
mutant must compile and fail the differential. Set `AT1_MEMORY_SANITIZE=1` for
ASan/UBSan, with `AT1_GENERATED`, `AT1_ELF` and `AGENT_OUT_DIR` set, or use the
portable AOT runner.

CMake, Windows source staging and SOURCE/PLAYER provenance include the new
adapter; resource receipts now contain seven hooks. The previous strlen test
also checks inverse composition with this new hook. These CPU tests do not
constitute a Windows PLAYER build, full archive-suite run, live gameplay test
or measured FPS improvement.
