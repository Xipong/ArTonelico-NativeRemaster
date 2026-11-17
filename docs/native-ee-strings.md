# Native EE string scanning

The resource AOT stage replaces the nonzero scanning iterations of the retail
`strlen` library function at `0x003d7064` with bounded host `std::memchr` scans.
This is a connected game-library consumer (115 static JAL callers), not a new
unused API. The stage pins the complete original AOT leaf, ELF instructions and
three resource/path caller sites before installing its three loop hooks.

Each batch preserves the complete EE register state and instruction budget of
the skipped iterations. The original AOT still handles the terminal chunk,
return and preemption. Batches are capped at 256 chunks, cannot cross RAM or
a budget boundary, and require canonical aligned addresses and original loop
constants/instructions. Watch mode or a failed guard leaves execution on AOT.
There is no persistent host state, allocation or guest-memory write.

The runtime owns the adapter through CMake. The Windows builder stages both
canonical files; source/PLAYER export binds their hashes and the six resource
hooks. No launcher option or emulator-only DMA fast path is introduced.

## Verification

`tests/test_native_strings.py` runs the actual production instrumenter against
the translated retail ELF, then compiles the original and transformed AOT leaf
into the same differential executable. The tested run passed 138400 checks,
480 cases and 831372 skipped chunks with ASan/UBSan. Checks compare the entire
CPU at each yield/return and unchanged RAM, covering alignments, terminal
chunks, low budgets, upper registers and RAM boundaries. A wrong-budget mutant
compiles but fails the differential as required.

Run through `tools/run_portable.py --aot`, or provide `AT1_GENERATED`, `AT1_ELF`
and `AGENT_OUT_DIR` when invoking the test. Set `AT1_STRINGS_SANITIZE=1` for
ASan/UBSan. The full Windows PLAYER build, archive integration suite and live
game campaign were not run for this change; no FPS claim is made.
