# Original System menu and checked UI bindings

The current PC settings UI is still the host quickmenu. A PC settings entry in
the original System menu is **not installed**. Builds using the checked UI
instrumentation stage route the original System draw through native widget
preparation, with a complete original AOT fallback. This prepares its existing
six rows; navigation, settings changes, draw packets and the GS renderer keep
their original owners.

## Native preparation used by the original System draw

The existing UI instrumentation stage replaces the entry to the original pure
preparation function `0x002cd860` with
`ps2::at1_system_menu::prepare`. The consumer is the original System draw
`0x002cda3c`, including Japanese runs where the RU text adapter is disabled.
`native/at1_system_menu.cpp` separates the native display calculation from the
small guest-memory/calling-convention adapter:

* `at1::system_menu::prepare` accepts ordinary values and layout data. It computes
  six highlight states, three option labels, two volume meters and the last
  mode value without CPU, GS, guest addresses or an emulated instruction loop.
* The adapter admits the original owner, caller, global pointer, template and
  table values before obtaining a bounded RAM view. It writes only the original
  widget fields, preserving the source settings, input state and disk files.
* It reproduces **all CPU bytes**, including caller-saved registers, HI/LO,
  untouched upper register lanes and the original **205-instruction** charge.
  Insufficient budget falls through to the original loop and its preemption.
* Memory watches, an unknown owner/caller, changed lookup tables and unsupported
  option/volume/mode values return false before any CPU or RAM mutation. The
  complete original function remains immediately after the injected call.

The owner admission comes from the actual source bodies. The wrapper reserves
1600 bytes and keeps that stack address in `r17`. Initialization passes template
`0x0042cb70` to `0x0011e34c`, whose original body directly stores its `a1` argument
into `owner[0]`; it does not clone the template into a heap allocation. The
wrapper passes the owner as the draw's `a1`. Draw reserves 32 bytes, sets `a0` to
that owner and calls preparation with return address `0x002cda5c`. Consequently
the admitted `sp + 32 == owner` and template pointer are properties of the real
consumer. The global pointer also matches the ELF `.reginfo`/bootstrap value.

The **same** `slps-25604-ui.json` profile owns the complete 476-byte original
function digest, unchanged AOT-body digest, global pointer and instruction
charge. The instrumenter decodes layout fields and lookup values from the
validated ELF, then emits a constexpr binding into `unit_0073.cpp`. There are no
retail addresses or texture IDs in the native implementation. All outputs are
in the UI receipt, including the generated binding and its digest. Removing the
prefix and one hook restores the input unit byte for byte.

### Differential evidence and its limits

`tests/test_native_system_menu.py` extracts the **unchanged real generated AOT
body**, checks its digest, and compiles it with the original `cpu`, `memory`,
`mmi` and `set32` helpers. It does not substitute a second semantic model as its
oracle. The suite compares all 1,468,944 combinations of six rows, eight boolean
option combinations, three modes and both volume ranges `0..100`, plus five
16-bit coordinate edge cases: **1,468,949 cases**. The five coordinate cases run
at the exact minimum admitted budget of **205**, and both original and native
consumers finish with budget zero. Every widget byte and the full
CPU state match. Fifteen separate refusal cases compare all 32 MiB of RAM and the full
CPU before/after. A full-RAM check also rejects writes outside the admitted
widget fields and test-controlled inputs.

Three additional cases run the actual hook plus preserved AOT body with budgets
0, 32 and 64. Each must yield at the original loop label `0x002cd898`, with the
same full CPU/widget state as the unhooked body, then resume at that label and
return to the original continuation. The harness supplies generated-unit
dispatch and a controlled `preempt` callback; it executes the unchanged source
function in both runs. This verifies the original yield/resume contract and
continuation PC, in addition to the earlier atomic `false` return. It does not
run production event scheduling, budget refill, thread switching or subsequent
caller code. These cases passed in both normal and ASan/UBSan runs; the merged
sanitizer run enables `-fno-sanitize-recover=all` and reports no diagnostics.

```sh
AT1_SYSTEM_MENU_GENERATED=/path/to/generated-raw \
  python -B -m unittest discover -s tests -p test_native_system_menu.py -v
AT1_SYSTEM_MENU_GENERATED=/path/to/generated-raw AT1_SYSTEM_MENU_SANITIZE=1 \
  python -B -m unittest discover -s tests -p test_native_system_menu.py -v
```

Without the exact ELF and a generated source directory the actual differential
test skips explicitly. `test_game_source_bindings.py` separately uses an
explicitly synthetic opcode-form fixture for decoder/instrumenter failures;
those cases are not the actual AOT oracle.

When `AGENT_OUT_DIR` is supplied, a successful run writes
`native-system-menu-checks.json` there. It binds the source files, runtime helpers,
ELF, profile, original AOT, generated harness and binary hashes, preserves the
actual compile/run commands and all nine alternating timing samples for both
implementations. Without that variable the runner keeps its original temporary
directory behavior and leaves no report file.

The same complete case set, including all three yield/resume cases, also passed
AddressSanitizer and UndefinedBehaviorSanitizer with
`-fno-sanitize-recover=all`. Sanitizer diagnostics therefore fail the test
instead of allowing a successful process exit after recovery. The new receipt
records the strict compile command and `sanitizer_recovery_disabled: true`;
earlier sanitizer receipts without that flag are separate evidence.
The traced cloud executor required `ASAN_OPTIONS=detect_leaks=0` because
LeakSanitizer cannot run under its ptrace supervisor; leak detection is not
included in that result. Sanitizer timings are diagnostic overhead, not a
production performance comparison.

The harness also alternates nine batches of 100,000 calls in the same executable.
A fresh run during concurrent validation recorded **104.072 ns original AOT /
111.616 ns native** median per call; its receipt preserves all nine samples.
Samples varied substantially (AOT 87.8–181.1 ns, native 89.1–387.3 ns), so this
run does not establish a speedup or a stable performance difference. The
component measurement includes harness overhead and is not a menu-frame, game
FPS or GPU measurement. The benefit verified here is the source-bound native
calculation and its compatibility contract. Frame pacing, visual output and
live-game behavior still require separate acceptance.

## Current consumer

`tools/instrument_ui_text_units.py` reads
`config/game-bindings/slps-25604-ui.json` through
`tools/game_source_bindings.py`. The profile is the instrumenter's authority for
its five UI guards, prompt sprite guard, delegated text-copy guard and two
delegated metric guards. Injection order and original game instructions are
preserved. Existing C++ observers remain version-specific; adding another JSON
profile alone does not port those observers to another game revision.

Admission checks the complete ELF SHA-256, ELF32/MIPS headers, actual PT_LOAD
mapping and each original instruction. It also checks one generated label,
the exact first AOT statement and the ordering of existing delegated observers.
VA-to-file translation no longer assumes a fixed offset in this instrumenter.
BSS, ambiguous mappings and cross-segment source spans cannot authorize hooks.

New UI input receipts use `at1-ui-unit-input-v2` and include `profile_id` and
`profile_sha256`. Regenerate old UI snapshots before applying this stage. Output
receipts retain `at1-ui-unit-output-v1` and add `source_profile` with the profile
identity, file digest, relative path and validator digest. This is a deliberate
build-input change; an old generated directory is not evidence for the new
instrumenter.

## Verified original path

The bound executable is retail `SLPS_256.04`, SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Addresses below are guest virtual addresses. The inspector reads the original
bytes and decodes the bound instruction forms; it never writes the ELF.

| Original element | Source evidence |
| --- | --- |
| Main-menu label | Native action ID **11**, `システム`, in the 14-row table at `0x00890b40` |
| Action dispatch | Entry 7 of `0x00a294cc` points to `0x002bf3ec`; its JAL targets `0x002cdaa4` |
| System lifetime | Wrapper `0x002cdaa4` reserves **1600 bytes** on the original stack |
| Initialization / enter | `0x002cd320` / `0x002cd39c` |
| Selector | Owner + **100**, initialized by `0x0011e7ac` with **1 column, 6 rows** |
| Current row | Signed halfword at owner + **1130** |
| Update | `0x002cd43c` calls original selector update `0x0011e830`, then uses six cases at `0x00a369b8` |
| Values / highlights | `0x002cd860`; row highlights use tables at `0x00892f40` and `0x00892f58` |
| Draw | `0x002cda3c` uses the original widget/render path |
| Cancel / cleanup | Original selector result **2** branches to the call of `0x002cd410`, then the wrapper returns |
| Widget template | `0x0042cb70`, **47 records** before the null-descriptor terminator, **48 bytes** each |
| Template origin | **(179, 52)**, decoded from initializer arguments; 52 is a coordinate, not a widget count |

The row update cases and highlight widgets are:

| Row | Update case | Selection widget | Left/right widgets |
| --- | --- | --- | --- |
| 0 | `0x002cd490` | 2 | 5 / 6 |
| 1 | `0x002cd510` | 9 | 12 / 13 |
| 2 | `0x002cd590` | 16 | 19 / 20 |
| 3 | `0x002cd610` | 26 | 28 / 29 |
| 4 | `0x002cd6c8` | 35 | 37 / 38 |
| 5 | `0x002cd780` | 41 | 45 / 46 |

These are native template indices, not host overlay controls. The existing
System row labels include sprite descriptors, so adding an ELF text catalogue
entry alone cannot add a new row. Increasing only the selector count also leaves
the six-case update and six-row highlight loop inconsistent.

## Reproduce the inspection

From the repository root:

```sh
python tools/inspect_game_menu.py --elf game-data/boot.elf
python -m unittest discover -s tests -p 'test_game_source_bindings.py' -v
```

The optional `--output` creates a new JSON report and refuses to replace an
existing file. The report records the profile/ELF/source-span digests, original
labels, control-transfer targets, selector/layout evidence and unresolved work.
`settings_entry_installed` remains `false`. The report is static evidence, not a
booted menu, navigation test, rendering comparison or performance measurement.

The portable suite covers malformed/ambiguous ELF mappings, immutable source
reads, exact instruction/profile drift, native menu table/bounds checks, genuine
instrumenter calls on explicitly synthetic AOT-shaped input, inverse equality,
and delegated observer ordering. When `game-data/boot.elf` is present, a separate
case verifies the actual retail System route rather than silently treating the
synthetic fixture as game evidence.

The earlier checked retail ELF was also passed through the repository's freshly built
EE translator, the existing text stage and this UI stage. The raw generated tree
contained 179 files. That earlier UI instrumentation changed only `unit_000C.cpp`; removing
exactly its includes and observer insertions restored every input byte. The two
metric observers and the copy observer were preserved once each. This verifies
real generated-source compatibility, while leaving linked-game and GPU
acceptance open. The native System preparation stage additionally changes
`unit_0073.cpp`; its exact inverse is now checked as well. Fresh
production-seeded translation also passed all eleven existing instrumentation
stages in their production order. The native C++ consumer and actual AOT
function compile in the differential harness. Compiling the complete generated
unit additionally requires Clang for the existing VU helpers; GCC cannot
compile that unit, and the runtime Clang gate remains intact.

## Next implementation gate

The next vertical slice must add a genuine child page using the original widget
and selector lifecycle. It needs a checked lifetime predicate for the active
System owner, a layout for the PC entry, actual confirm/return transitions and
original text rendering for labels and values. Settings commands must then cross
to the existing host-thread transaction backend and return their results to that
page, preserving preview/rollback and focus-loss behavior. Validate in Japanese
and Russian through enter, edit, apply, cancel, return and reopen with fresh
user-data before enabling the entry. Opening quickmenu from the System branch
would not satisfy that gate.
