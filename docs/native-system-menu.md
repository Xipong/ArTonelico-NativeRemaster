# Original System menu and checked UI bindings

The checked UI stage now contains a genuine seventh System entry and a PC child
page, using the original selector, widget list and text-widget constructor, not
quickmenu or a host overlay. `host/window.cpp` publishes availability and executes
its single-request mailbox through the same settings transaction as the debug
menu. The UI-thread contract is in
[native-system-menu-host-seam.md](native-system-menu-host-seam.md). Without that
consumer, the runtime retains the original six-row System menu.
All original AOT functions remain as fallback. The established native six-row
preparation and its exact CPU/instruction-budget contract are preserved.

## PC page CPU vertical slice

The source-bound wrapper reserves a private **6144-byte stack extension** only
when the host backend is available and caller/GP/alignment/RAM/ELF-end admission
passes. The original 1600-byte owner, initialization, selector reset, frame loop,
cleanup and register restoration still execute. A private clone retains the 47
original widget records and appends a type-15 text entry; the child has its own
null-terminated text-widget list. No global template, game settings or save is
modified. The existing six update cases remain complete, while handled new-page
updates explicitly branch to their original epilogue.

The child shows resolution, fullscreen, presentation FPS, cursor, internal scale
(marked restart), apply/keep and back/cancel. The real selector supplies wrapping,
confirm and cancel; an asynchronous single-request mailbox crosses to the host
transaction. It waits for acknowledgement, refuses stale/duplicate replies and
returns to the original parent only after successful cancel/rollback. Host reset
invalidates pending work; the guest owner/header/widgets are ordinary serialized
stack RAM. The original epilogue releases the extension after restoring its frame.

`tests/test_native_system_page.py` checks the actual complete generated consumer
bodies before compiling them. The CPU witness runs System wrapper/init/enter/
update/draw/leave, selector and widget-list traversal and text-widget constructor;
scheduler refill, decorative animation and GS/font leaves are controlled fixture
boundaries. It exercises the real `host_settings::Session` with an owned INI and
a modeled live-window setter: enter, FPS changes through 120/165/200/240, preview,
focus-loss rollback, re-edit, keep/save, cancel, return, reopen and pending reset.
The latest normal and strict ASan/UBSan executions each observed **19 host
requests, 53 draws, 437 text-widget consumers, 5 atomic reserve refusals and 225
original preemptions/resumptions** with a bounded 64-instruction refill fixture.
That refill is not the production scheduler. A second test instruments the real
text-stage tree; removing the new page hooks/prefix and existing preparation hook
restores `unit_0073.cpp` byte for byte. Only it and `unit_000C.cpp` change.

Labels are Latin text lowered to **95 verified fullwidth/CP932 pairs** in the
original bank-0 FontList, at 14 px with a 30-glyph display bound. Raw ASCII is
not sent to the renderer: the real lookup returned -1 for `PC`, causing the
bitmap consumer to read before the font bank. The extended witness executes
the actual type-15 style/init, classifier, glyph lookup and 10,312 bitmap-copy
operations. Original FontList/bitmap/template bytes remain unchanged.

The rebuilt Windows/WGPU page has been visually checked: seven readable rows
inside the original System frame, no garbage tiles or host overlay. Real entry
reaches the host `begin` command. New Russian labels remain a separate missing
feature; this page uses the same Latin labels in JP and RU sessions.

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

## Native PC-page rendering in current source

`system_page_binding` derives the child help well from the original System
Sound plate (record 40), horizontal caption inset (44), and the three frame
columns of record 43. The columns point into `AT_CONFIG_PARTS` at U=104–127,
V=0–125. The child layers the original frame over the original fill using
the game's type-11 nine-slice: V=0–7 and 118–125 keep their height, V=8–117
fits the shorter well. The speaker and label textures are not copied. The
two fallback type-15 records share the existing help string slot. The typed
text, original root entry, selector and stack lifetimes are unchanged.
`native/at1_system_menu.{cpp,hpp}` are the build overlay inputs. Keep the
tracked copies under `upstream/runtime/runtime/{src,include}` byte-identical:
the runtime CMake target compiles the runtime path, and the source export and
tests use the canonical/mirror contract.

The next bounded slice replaces the admitted child list, not a host overlay:
real widget runtime → original DMA flush/resume → native font assets/geometry →
independent RGBA canvas → direct compute framebuffer bridge. Unsupported targets
explicitly fall through to the original list/glyph consumer. Original root rows,
selector and game settings stay on their existing route. Native PC labels use
[authenticated Rodin or the bundled Windows fallback](native-pc-rodin-font.md);
the original-font fallback remains Latin/fullwidth. See
[source contracts, integration changes and deferred QA](native-ui-render-slice.md).
Focused AOT/CPU tests and Windows syntax cover admission and the nine original
frame segments. A linked RX 6800 XT Windows run (QHD, 4:3, RU opening, frames
2040 and 2460) opened the original System and its PC child via the title menu;
the real host consumer accepted the open request. Two independent reviewers
compared 1:1, unresized crops. Both accepted the restored frame and separate
readable help line. They noted that the bottom/right edge is more pronounced
than the stock example and that a line to the right could be background art.
The run does not certify every help string or in-game entry. The frame archive
is `logs/agent-runs/at1-whole-title-live-a0ca80068a714724a66fd9c7fd3a32f3/kept/out/public-probe.zip`;
lossless crops and crop coordinates are in
`builds/ArTonelicoNative/private/evidence/whole-title-pc-settings-1x-review-20261120.zip`.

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

## Remaining integration gate

Connect the documented mailbox to the existing host-thread settings transaction,
without routing it through quickmenu. Rebuild with fresh UI receipts and validate
the new entry/page in Japanese and Russian through enter, edit, preview, keep,
focus-loss rollback, cancel, return, reopen and quickload with fresh user-data.
The CPU tests establish translated consumer/lifecycle behavior, not linked-game
or GPU/font acceptance. Localized new labels require their own real text binding;
ASCII is an explicit current limitation, not a claim of Russian integration.
