# Pending EE interrupts: upstream compatibility import

Source: [ps2-native-recomp 82b8f2f8](https://github.com/exoteric33/ps2-native-recomp/commit/82b8f2f8e69a2c286886a1b9714798bf92190748), MIT;
notices remain in `upstream/runtime/LICENSE`.

An interrupt already pending when EI or MTC0 Status enables delivery is serviced
before the caller continues. A syscall returning with delivery enabled and an
interrupt pending sets the existing dispatcher unwind flag. The guarded nested
handler path preserves caller context; rescheduling remains at a safe point.

The import is limited to `runtime/src/kernel.cpp`, its regression and build
registration. AT1 allocator/text-call guards, native callbacks, pacing and other
local kernel changes remain. This complements the earlier ADMA/noise import;
it is a correctness fix in the EE compatibility layer, not another subsystem
converted to native game code.

## Validation

- Original upstream test against pre-import kernel: 3 failed checks (EI, MTC0,
  syscall unwind). Patched kernel: zero failures.
- Extended test passes UBSan: IE/EXL/ERL masks, unrelated COP0 register,
  simultaneous DMAC/INTC causes and caller full-width register/PC/status restore.
- `tests/test_ee_pending.py` compiles actual production `kernel.cpp`, `hw.cpp`,
  `system.cpp`, so syscall routing, interrupt registers and context save/restore
  are not fixture reimplementations. Unrelated graphics/SIF reset boundaries
  are stubbed. Unexpected device access or guest dispatch aborts. Handlers use
  upstream's immediate `kHandlerReturn` sentinel, so this does not validate a
  complete game's interrupt handler or generated-code dispatcher.
- The GCC-only compile seam supplies an unused VU min intrinsic required by an
  included header; it does not alter production source or execute VU arithmetic.
- Full Clang runtime target: `ps2eipendingtest`. Isolated regression:
  `AT1_EE_SANITIZE=1 python -m pytest -q tests/test_ee_pending.py`.

No full Windows runner or live-game validation is claimed here.
