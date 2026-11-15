# Original System menu and checked UI bindings

The current PC settings UI is still the host quickmenu. This change does **not**
install a PC settings entry in the original System menu. It establishes the exact
retail source path and removes the UI instrumenter's separate address table, so
the next menu change can be tied to the original selector, widgets and cleanup.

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

The checked retail ELF was also passed through the repository's freshly built
EE translator, the existing text stage and this UI stage. The raw generated tree
contained 179 files. UI instrumentation changed only `unit_000C.cpp`; removing
exactly its includes and observer insertions restored every input byte. The two
metric observers and the copy observer were preserved once each. This verifies
real generated-source compatibility, while leaving linked-game and GPU
acceptance open.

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
