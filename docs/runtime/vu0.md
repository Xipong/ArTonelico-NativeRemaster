# VU0 execution and microprogram compilation

VU0 macro instructions in EE AOT already become native C++/SIMD helpers from
`ps2/vu.hpp`. They can still carry gameplay and source-time effect calculations;
replacing a whole algorithm is separate from changing its arithmetic backend.

VU0 micro mode has an AOT compiler and an exact interpreter. Both use 4 KiB
instruction and data memories, truncating arithmetic, architectural MAC/status
flags and VI0. HiP rendering belongs to native scene owners and shaders;
there is no VU1 interpreter, registry, code/data memory or XGKICK transport.
[Native execution boundaries](native-vu-assessment.md) describe the owners of the
former VU effect work and the remaining VU0 execution. Historical measurements
are linked there.

VIF0 MPG invalidates only the changed 512-byte instruction pages. Cached entries
whose reachable instructions are untouched retain their bindings. Unbounded
writes and checkpoint restore invalidate all VU0 bindings. `XTOP` is zero and
`XITOP` reads VIF0's latched ITOP.

## Record and build

The host can record unknown VU0 entries into the existing `vu0` directory beside
the game. `PS2_VU0_RECORD=<directory>` selects an explicit location. Each recording
is `%016llX_%04X.bin` (key and byte entry address), exactly 4096 bytes.

```sh
vurecomp <vu0-directory> <generated-directory>
```

The compiler validates code size, alignment and the reachable-code key. It emits
`vu0_NNN.cpp` and `vu0_table.cpp`, registered with `register_generated_vu0()`.
Unresolved VU0 entries use the exact VU0 interpreter. A compiled indirect call
that encounters changed code restores registers and its write footprint before
restarting from the original entry. Unsupported graphics-only instructions are
not generated as VU0 programs.

## Differential validation

- `PS2_VU0_INTERPRET=1` forces the reference path.
- `PS2_VU0_VERIFY=1` compares architectural registers and all 4096 data bytes from
  identical initial state, keeps the reference result on mismatch and rejects
  that compiled key for the rest of the process.
- `PS2_VU0_STATS=1` reports compiled calls, interpreted calls and restarts.

`python3 upstream/runtime/scripts/test_vu0_codegen.py` runs synthetic instruction programs with a
C++20 compiler supporting `std::format` (`CXX` selects it). It covers arithmetic,
branches, flags, code/data wrap, recording, code replacement, compiled-call
rollback, host stop and instruction budgets. Real game recordings remain local.

The [runtime execution contract](../build/native-only-pipeline.md) separates
VU0 gameplay computations from the [native graphics owners](../rendering/native-render-ownership.md).
