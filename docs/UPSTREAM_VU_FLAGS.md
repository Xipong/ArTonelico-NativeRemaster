# Compiled VU1 exit and sticky flags

Adapted from [ps2-native-recomp 127cbbdd](https://github.com/exoteric33/ps2-native-recomp/commit/127cbbddef685d05de71f59b956acd3f99c0f495), MIT; attribution remains in `upstream/runtime/LICENSE`.

A VU1 program that does not read flags can still leave MAC/status for the next
program. Previously compiled programs could leave stale flags. Sites whose MAC
result is dead must also contribute sticky status bits. The generator now retains
the final live result and accumulates sticky bits from the other flag sites.
The fast path skips sticky accumulation only when the relevant sticky bits are
already set. `vurecomp 15` changes the existing live-library stamp so previous
generated libraries are rebuilt rather than silently reused.

This imports the donor's generator, flag-helper and differential-test changes,
not the separate incremental VU recording-order overhaul. Local VU0 stop checks
and per-unit ITOP support are preserved. It improves the correctness of native
compiled vector programs; it is not a complete native game renderer.

## Reproduce

From `upstream/runtime` with Clang supporting C++20 `std::format` and Node:

```sh
VU_RANDOM_PROGRAMS=30 VU_BUILD_JOBS=1 python3 scripts/test_vu_codegen.py clang++
```

The bounded run uses actual production code generation, generated C++, VU
interpreters and Wasm translation, without a game disc or a substitute vector
arithmetic implementation. The default remains 450 random programs and three
build workers; the environment settings permit sequential low-memory smoke
tests. A 30-program run covers the classic random instruction pool only, not
the later wide-program pool in the full 450-program test.

This is not a Windows full-runner build or evidence that a specific AT1 scene
had this defect. Regenerate the port's native VU libraries when rebuilding.

## Verified bounded result

Clang 19.1.7 (official Debian 19.1.7-3+b1 packages), x86-64, with the command
above passed SSE2, SSE4.1 and AVX2 configurations: 30 random and 30 flagless
program comparisons; 240 late/eager flag runs per configuration; eight native
regressions per configuration; 23 stall cases in both interpreters; eight Wasm
regressions and 21 Wasm stall cases. One random run is intentionally not compared
with VU0 because its hardware-style truncation differs; it is compared with VU1.
The 450-program run exceeded the local memory budget and was stopped, not passed.

Baseline code fails all 30 flagless comparisons against the real interpreter
(e.g. seed 0 leaves MAC/status `2BDB/02C` instead of `0000/0E0`). For that
baseline-only experiment the test's generated-code-name guard was bypassed
so it could reach the semantic comparisons; production arithmetic was unchanged.
The patched bounded run passes all 30. No game assets are part of the tests.
