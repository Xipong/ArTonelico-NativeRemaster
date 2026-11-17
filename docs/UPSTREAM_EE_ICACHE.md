# EE instruction-cache/module selection import

Source: [ps2-native-recomp 15a50b77](https://github.com/exoteric33/ps2-native-recomp/commit/15a50b77a526f779befa7addb820478485947bdc), MIT.
Notices remain in `upstream/runtime/LICENSE`.

`FlushCache`/`iFlushCache` modes 2 and 3 discard cached window-to-native-image
matches so rewritten instructions are checked again. The compiled modules
remain available. Modes 0 and 1 retain their existing behavior. This fixes an
unchanged function entry with a rewritten delay-slot instruction selecting an
old native module; it is a dispatch correctness improvement, not new native
game logic.

Validation uses the donor synthetic test with actual production `dispatch.cpp`,
`kernel.cpp`, `hw.cpp`, `system.cpp`: 3 syscall encodings x 4 modes, 12 passes
under UBSan. Old sources fail mode 2 by selecting the old image. After the fix,
unmatched instructions do not inherit a cached module, and restoring a valid
image reuses its retained compiled implementation. No host compiler subprocess
or game asset is needed. Unrelated peripherals and dynamic compilation are
explicit fail-fast fixture boundaries; the two UnitFn bodies are synthetic
native functions, selected by the real dispatcher. The existing pending-EE
interrupt regression also still passes with UBSan.

Full-runtime CMake target: `ps2icachetest`.
Isolated test: `AT1_EE_SANITIZE=1 python -m pytest -q tests/test_ee_icache.py`.
This is not full Windows/game validation. Save-state-load cache invalidation
is a separate audit item; this change only covers the guest cache syscalls.
