# Native PC controls, prompt slice and window cursor

Current update: [native prompt canvas and explicit-PRIM fallback](native-prompt-canvas.md)
replace the old REGLIST/PRE assumption described below. PRE is ignored for
REGLIST; the current packet explicitly writes PRIM. Direct drawing is limited to
already-drained packet contexts with checked blend/depth state and GS retirement.

## Delivered scope

The actual JP help/settings bottom-row string at **VA `0x00a368e0`**, ELF file
`0x009378e0`, contains `選択IM04　決定IM00　戻るIM01`. Its original producer uses
`0x2cceac–0x2ccebc -> 0x2c5554`; `0x2ccf48` also selects this source. The existing
native text object reaches `0x132af0` (measurement) and `0x13233c` (drawing).
The real control dispatcher is `0x133128`; its IM branch at `0x133304` obtains
sprite descriptors from `0x58dfc8`. These are **sprites, not ordinary glyphs**.

`native/at1_input_prompts.cpp` now admits **six exact source identities** (the
original plus five bounded additions), not any string containing IM00/IM01:

| Native source VA | ELF file offset | NUL-inclusive bytes | Source meaning / protected controls | Original producer LUI / JAL / ADDIU |
|---|---|---:|---|---|
| `00a368e0` | `009378e0` | 71 | Original help select/confirm/back: IM04, IM00, IM01 | `002cceb0–002cceb8` |
| `00a36928` | `00937928` | 71 | Help select/page/back: IM04, IM05, IM01 | `002cd138–002cd140` |
| `00a36970` | `00937970` | 71 | Settings select/change/exit: IM04, IM05, IM01 | `002cd3f0–002cd3f8` |
| `00a3c810` | `0093d810` | 71 | Buy-item selection, confirm/back: IM00, IM01 | `002dc15c–002dc164` |
| `00a3c868` | `0093d868` | 71 | Sell-item selection, confirm/back: IM00, IM01 | `002dcb0c–002dcb14` |
| `00a41608` | `00942608` | 29 | Equipment-menu selection, confirm/back: IM04, IM00, IM01 | `0030ead4–0030eadc` |

The actual ELF is 9,974,324 bytes, SHA-256
`2f0a3fe2d10574660ce201ce670d4f6e74568e15be83b9d879c58e1717fa5a15`.
Offsets above are resolved through its file-backed **PT_LOAD**, not an assumed
universal VA displacement. Exact NUL-inclusive bytes live in the production
allowlist; independent lengths/full source hashes are pinned in
`tests/test_native_input_prompts.py` and retained in its compact receipt.

All five added producers call the original **`0x2c5554`** setter, which stores
that exact source at holder+104 and activates the holder through `0x2c568c →
0x11e504`. The bounded original `0x2c55a8` consumer publishes it to the type15
bitmap-text widget at `0x418530` (pointer field `0x418548`). The unchanged
`0x116510` widget-to-text constructor then reaches actual `0x132af0` measurement.
Focused compiled witnesses execute these producer/setter/widget/constructor/
measurement bodies with explicit traps at every removed fallthrough boundary.
They prove this consumer chain, **not complete menu-state/input execution**.

Only existing **IM00 confirm and IM01 back/exit** tokens receive PC legends.
The two added help/settings rows have no IM00: they replace **back only**, never
invent a confirm icon. IM04 selection and IM05 paging/changing remain native.
The original sprite descriptors and each source's producer instruction triple
are checked at admission and at the draw leaf, alongside the existing GP,
entry instructions, immutable object/layout and icon-table/20×22 guards.
Copied/translated layouts must retain that source's exact token order and
multiplicity; only the source owner's explicit `prompt_source_identity` grants
copied identity. The approved 263-row RU catalog contains the three help/settings
sources, not the new shop/equipment rows; their JP identities work without
expanding or modifying the translation catalog.

Unknown source pointers (even identical retail/copy bytes), controls/layouts,
controller families and unbound/unsupported key names stay native. Story/tutor,
battle HUD, other menu/footer identities, IM02/03/04/05/06 and unrelated sprites
are **not** broadly patched. In particular `0xa5fa88` means fast-forward/skip,
not confirm/back, despite its IM00/IM01 pair, and is explicitly refused.
Duplicate buy/sell text at other retail addresses is not implicitly admitted.
This is bounded source coverage, **not full-menu or full-campaign coverage**.
Battle pointer dispatch remains a separate owner; this lane did not modify it.

## Actual input profile

`host/keymap.cpp` owns the single PC profile. `host/at1_host_input.hpp` consumes
its bindings for semantic actions and prompts. The historical raw-controller and
earlier desktop profiles and their automatic migrations have been removed.

| Action/native consequence | New PC default |
|---|---|
| Confirm / PS2 Circle | Enter, keypad Enter, Space, E; existing middle mouse alias retained |
| Back/cancel / PS2 Cross | Esc, Backspace |
| Game menu / PS2 Triangle | Tab, T |
| PS2 Start | P |
| PS2 Select | F3 |
| PS2 Square | Z |
| Host quick menu | F1 unchanged |

Arrow/WASD/stick and remaining bindings retain the existing owner. New file
creation and explicit Restore Defaults use this profile. Existing custom input
maps are **not migrated or rewritten**; display labels are selected from the
actual active configuration, not the table above. The startup title/key card
exposes actual bindings. No save, ISO, HD pack, launcher, JP/RU selection or
published output was modified. Japanese remains the default gameplay mode.

`pad_mask()` is the shared production polling/test owner: **SDL A -> native
Circle/confirm**, **SDL B -> native Cross/back**. On PlayStation SDL A is Cross,
so Cross confirms and Circle goes back. Xbox uses A/B. Nintendo Switch Pro
labels account for SDL2's actual `SDL_GAMECONTROLLER_USE_BUTTON_LABELS` hint:
its SDK default is **1** (printed A/B); positional mode 0 displays B/A instead.
Unrecognized controller families do not borrow guessed Xbox/PS symbols.

Activity is accepted only after window/focus/menu/blocking guards and desktop
state processing. Mapped keyboard presses, new accepted semantic pointer pulses,
controller buttons and meaningful axis deflection may select device/family.
Connection, idle jitter, unmapped cursor motion, unsupported clicks, old pointer
pulses and a held stick/Select cannot repeatedly steal mode back. Axes use
16000 activation / 8000 neutral hysteresis. Deferred gamepad Select selects a
mode only when it was actually delivered rather than reserved for the host menu.

## Contextual title-opening confirm (next iteration)

The original title entry `0x2d387c` already masks decimal **8200 = 0x2008**
(Start | Circle): Enter/Circle did not need a global Start mapping there. The
missing consumer was the opening movie's **Start-only** poll. The existing
`at1_fastboot::SkipOpening` owner now binds the actual loaded retail ELF by full
SHA-256 in passive mode on ordinary cold boots without replay/state. Only after
its certified title caller `0x2d37dc`, movie35 / `movie/AT_OP01.sfd`, captured
context and all original source/readiness/31-picture/skip-lock guards does a
Circle edge in the original `0xadea30` word provide the local masked Start
operand at `0x14cf00`. No pad/RAM/global keymap is changed.

Thus Enter/keypad Enter/Space/E and other accepted Circle aliases can skip that
one title opening, not story movies or battle pause. No input means no skip.
Esc/Cross remains cancel; P/Start retains its original behavior. Original
nonzero-result → decoder cleanup/return runs normally. Passive mode rearms only
on a new certified title entry after cleanup. State load, warm reload/reset or
replay cancels it without introducing a global warm-state prohibition. Explicit
`--skip-opening 1` retains the existing one-shot automatic skip and cold-only
restrictions. No new general InputContext framework was introduced.

Source/native-fixture proof is recorded in `docs/performance-and-fastboot.md`.
The combined Windows build/export is deferred to the parent iteration; no game
was launched or active user-data/config touched for this slice.

## Native layout/draw contract

Each measure/draw entry captures one immutable device/binding snapshot. Every
prompt within that invocation uses it, even if the window owner publishes a
new device concurrently. Each new draw takes the latest snapshot. **No glyph
or PS2 icon cache is mutated**, and prompt rectangles are emitted anew, so a
mode/keybinding change cannot leave a cached old icon.

The original 20x22 sprite footprint remains 320x352 fixed units before native
scales. Native measurement, line arrays, global/local scales, alignment, gaps,
ordinary count48, `floor(iconWidth/D)` count52 and consumed length4 remain with
the original dispatcher. The prompt hook at **`0x133400`** emits untextured,
alpha-blended native GS **REGLIST RGBAQ/XYZ2/XYZ2 sprites** into the game's own
packet context, then continues at **`0x13342c`**. This is not an SDL/host overlay.
Native alpha, Z and caller geometry are retained. Keyboard keycaps use a small
built-in geometric bitmap alphabet, not the font provider's glyph API.

If the native 512-qword batch would overflow, the hook schedules the original
**`0x10694c` packet-flush owner** through normal AOT continuation and preserves
the caller registers across that additional native call. Harness evidence
checks this handoff and a **controlled** completion/queue rotation; it does not
claim an actual GS submission or live scheduler/render acceptance.

## Cursor assets and ownership

Hand-authored source: `assets/cursors/at1-crystal.svg`. Silver/blue graphite
arrow with violet crystal/rune accent; no paid/generated art. Transparent RGBA
exports: `at1-crystal-{32,48,64}.rgba`. File format is 8-byte `AT1CUR01`, then
little-endian uint32 size/hotspotX/hotspotY and exact size*size RGBA bytes.
`tools/build_input_cursor.py` reproduces them from the SVG using the existing
shared Pillow installation. Visual preview: `assets/cursors/at1-crystal-preview.png`.

Current scaling, hotspot, mouse-intent/focus/F1 visibility and native resource
evidence belong to **[native-cursor.md](native-cursor.md)**. In particular,
selection is not DPI-only, and cursor intent is separate from accepted-action
prompt device. This document does not duplicate that policy or rerun its stable
cursor proof. The host uses window-owned SDL cursors, never system-cursor
settings, pointer warps or click-coordinate offsets.

## Parent integration — not performed by this lane

1. Mirror canonical `native/at1_input_prompts.hpp` to runtime/include and `.cpp`
   to runtime/src. Add `.cpp` to the relevant native CMake/source-binding owner.
2. Mirror the updated canonical `at1_ui_text.*` (new source-identity query only).
3. Stage fresh generated units with the updated `instrument_ui_text_units.py`
   AFTER the existing text-ascii stage; do not patch sealed generated/published
   outputs or apply twice. Existing UI hooks remain; the additional prompt hook
   is recorded separately in `prompt_hooks`. New entry ordering is UI observer
   then prompt begin; exits end the prompt before restoring the UI source.
4. Include `host/at1_host_input.hpp` and `host/at1_cursor.hpp` plus window.cpp in
   host source binding. The existing keymap parser/profiles were not edited.
5. Add these exact runtime payloads to exporter required inventory next to EXE:
   `assets/cursors/at1-crystal-32.rgba`, `-48.rgba`, `-64.rgba`. Keep SVG,
   generator and preview in source/provenance inventories as appropriate.
6. Coordinate-only pointer consumers (menu/crafting/recipe and the separate new
   battle lane) do not emit a synthetic dialogue pad pulse. At their **positive
   native action acceptance**, the coordinator owner must call
   `ps2::at1_input_prompts::accepted_input(Device::keyboard_mouse)`. Do not switch
   on mere queue insertion/hover/unknown-widget refusal. This lane cannot edit
   that coordinator; its host tracker currently observes actual key/button
   mapping and accepted dialogue pulses, not later coordinate-command outcomes.
7. Build only from settled writers and perform the actual game/GPU gate:
   help/settings prompt with keyboard/custom mapping, PS/Xbox accepted input,
   repeated mode changes, large packet batches, 4:3/widescreen placement and
   both native/selected GS paths. Validate cursor visibility/focus/DPI in that
   actual window. This lane made no production build and launched no game.

## Focused expansion evidence (CPU only)

```sh
scripts/agent-storage run --task at1-prompt-contexts-final \
  --keep out/native-input-prompts/source-receipt.json \
  --keep out/native-input-prompts/cpu-result.txt -- \
  scripts/agent-python projects/ArTonelicoNative/tests/test_native_input_prompts.py
```

Retained GREEN:
`logs/agent-runs/at1-prompt-contexts-final-788e2484993f4eae896c5a5632b65519/kept/out/native-input-prompts/`.
**1 focused test PASS**: all six exact source identities, five original producer
witnesses, actual native measurement/control-dispatch drawing, default Enter/Esc,
remapped Q/R, PS Cross/Circle, Xbox A/B and frozen per-invocation snapshots.
The two added catalog-owned sources also draw translated IM01 through the real
`prompt_source_identity` query and restore their original pointers/scopes.

Each added context checks unknown source/device/key refusal, native IM04/IM05
fallthrough (where present) without CPU/packet mutation, exact descriptor/source/producer/GP and
token-order/missing-token refusals, post-scope refusal, original line geometry,
advance/count48/count52/consumed length, alpha/Z/color restoration and controlled
512-qword flush completion. A disposable **old single-source allowlist control
fails** at `new source missing native measure scope`; production is never rolled
back to obtain RED. Source hashes and the expected control failure are retained.
The expanded checks are also included by the existing UI AOT harness.

No new production AOT labels, public prompt API changes, UI/catalog/compiler or
cursor-code changes are needed. The current broader `tests/test_native_ui_text.py`
run passed **4 tests**, including the sibling's western ellipsis/choice path:
`logs/agent-runs/at1-prompt-ui-diagnostic-dab0e39edd4c486097802ed58dad6774/kept/out/native-ui-text/`.
This remains a diagnostic across concurrent writers, not a settled parent
build/export certificate.
Actual game/GPU/visible-input acceptance remains unperformed and blocked; it is
not required to deliver this source/CPU-tested expansion. No runtime build tree,
ISO/HD data, user cards/configs or frozen releases were written.

## Reproducible earlier input/cursor evidence

```sh
scripts/agent-storage run --task at1-pc-input \
  --keep out/pc-input-receipt.json --keep out/pc-native.json \
  --keep out/aot-result.txt --keep out/prompt-preview.png -- \
  scripts/agent-python projects/ArTonelicoNative/tests/run_pc_input_prompts.py
```

Final retained evidence:
`logs/agent-runs/at1-pc-input-final-91573e7f753942d6acda31b4d6c3cd03/kept/out/`.
**47/47 real Win32/SDL no-game checks PASS**, exact production window.cpp
Windows syntax PASS, 2 source/compiler/AOT test methods PASS. Actual SDL virtual
A/B and five PC-key masks are written by the host harness and consumed by the
original native menu `0x11e830`: all **7** reach the correct real return1/return2
confirm/cancel consequence. PS family input classification is controlled in the
no-game fixture, not a claim of physical-controller hardware acceptance.

The original AOT `0x133128` executes IM00/01 through the new packet emitter;
packet bytes differ for Enter, PS Cross/Circle, Xbox A/B and custom Q, remain
frozen during one layout, and preserve native measure/count/consume semantics.
Translated UI source identity/restoration also passes. The retained
`prompt-preview.png` is decoded **from those native packet bytes**, not a game
screenshot. Both cursor and packet previews were visually inspected.

Existing no-game transport/snapshot regression runner also PASS:
`logs/agent-runs/at1-input-regression-58163908cc4e47668711ac6ab7a421c8/kept/out/`.
Full-game visual/GS flush acceptance, broader sprite consumers and production
package closure remain explicit parent gates, not inferred from green CPU tests.
