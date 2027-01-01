# Adaptive button legends and window cursor

A prompt answers “which binding performs this action?” The cursor answers “is the player using a pointing device here?” Neither grants permission to activate the game widget. Change [bindings and input ownership](native-input-events.md), [widget hit testing](native-pointer-ui.md), or the legend below according to the symptom.

## Which button is displayed

[at1_host_input.hpp](../../../upstream/runtime/host/at1_host_input.hpp) resolves the active binding. The first configured keyboard/mouse binding normally determines the pictured key. An acknowledged menu with the dedicated Escape command displays its Escape keycap for Back. Mapped key presses, accepted pointer actions and delivered port-0 controller input choose a family in event order. Connection, hover, reserved hotkeys and held stick drift are not a device switch; stick activation is above 16000 and re-arms below 8000. Port-0 disconnect restores keyboard/mouse. SDL A/B map to native Circle (confirm)/Cross (back): Xbox displays A/B; PlayStation displays Cross/Circle. Nintendo Switch Pro and paired Joy-Cons use printed A/B when `SDL_GAMECONTROLLER_USE_BUTTON_LABELS=1`, B/A in positional mode. Unknown pad families retain the original sprite.

[at1_input_prompts.cpp](../../../native/at1_input_prompts.cpp) owns `sources[]`: **17** pinned retail string identities with producer instructions, NUL-inclusive bytes and token sequences. They also work without a Russian text package. These are not global replacements for IM tokens.

For other campaign UI footers, the AT1UI01 owner can provide a static, exact ELF
row with its original bytes. Only a complete inline-glyph/IM layout is eligible:
`決定IM00` means confirm and `戻るIM01` means back. Repeated ambiguous labels,
unknown controls, external dialogue choices, unmatched source bytes and changed
control order are refused. With a verified Back action in the same footer,
`ページ切替IM03` (Items/Status) and `ウインドウ非表示IM02` or `窓消去IM02`
(Extra) also admit the configured keyboard/mouse Triangle and Square bindings.
These two actions retain native controller art. Other uses of IM02/03,
directional and selection tokens stay stock. The proof and actual bindings are frozen for the invocation; the original
interpreter/descriptors and source bytes are checked again at the glyph leaf.
This covers newly translated menus as a class without a per-location icon patch.
The producer-pinned contexts retain the stricter instruction and byte checks.


| Game screen | Eligible source VA(s) | Meaning |
| --- | --- | --- |
| Help and System | `a368e0`, `a36928`, `a36970` | First has confirm/back; the other two have back/exit only. |
| Shop buy / sell | `a3c810`, `a3c868` | Confirm/back in the selection footers. |
| Equipment | `a41580`, `a415b0`, `a41608`, `a416d0` | Character, slot and item selection; confirm/back. |
| Formation | `a2d508`, `a2d550`, `a2d598` | Character, swap and Reyvateil selection; confirm/back. |
| Install | `a606b8` | Character selection; confirm/back. Same bytes as `a41580`, distinct producer. |
| Album music / movie | `a3b620`, `a3b8d0` | Play/back; leave IM04 intact. |
| Crafting recipe / quantity | `a5f980`, `a5fa18` | Confirm/back; leave IM06/IM05 intact. |

In the 17 producer-pinned contexts above only IM00 (confirm/play) and IM01 (back/exit) are eligible. IM02–06 remain native. `a5fa88` means fast-forward/skip despite the same tokens: refuse it. Copied/translated layouts need the explicit source identity from the text owner **and** original token order/multiplicity. Identical bytes at another address, unsupported label/device, unbound action, or changed descriptor falls back to the game. See the [text consumer](../../ui/typography/native-ui-text-consumer.md).

## Draw or extend a legend

Trace the original producer through setter `0x2c5554`, widget publish `0x2c55a8`, constructor `0x116510`, measurement `0x132af0`, and IM sprite dispatcher `0x133128`. Each measured/drawn invocation snapshots the device and bindings once; do not rewrite cached glyphs or change metrics between tokens in one invocation. The draw leaf at `0x133400` replaces ink within the original 20×22 sprite and resumes at `0x13342c`; native advance, alignment, alpha and Z remain. Rasterize strokes into disjoint original-size cells before emitting spans, so narrow lines survive rounding and are not alpha-blended twice. Enter, Space, Backspace, Tab, Shift, mouse buttons/wheel and face buttons have distinct silhouettes; keypad Enter is `KPENT`, long names include `PGDN`, `CAPS`, `PRTSC`.

For text keycaps, fit each letter separately into the final pixel grid.
Keep a clear column between letters and split five to seven characters across
two lines. Coalesce identical adjacent row spans without filling counters or
blending pixels twice. The second page prompt next to the Items page number
is a separate texture label, not a text token. Only that authenticated sheet
slot (caller `2c6368`) may reuse the immutable 20×22 key raster published
with the binding. Unbound, unsupported or controller input retains the
original triangle. The [same sheet identity](../../../native/at1_item_sheet.hpp)
keeps this decorative slot out of the Items pointer roster on both devices:
a keyboard canvas replaces the original draw and cannot confirm its sprite.
Missing actual row or tab primitives still invalidate the interactive image.
The page legend itself is not a mouse target.

Production publishes each disjoint span as a `screen_source::Draw` to the ordered native screen queue. Source coordinates, alpha (including zero) and depth are copied before the guest continuation resumes. The source author supplies explicit material effects for the final primitive and color. The queue owns every draw; an unavailable or rejecting consumer is an error. The producer creates no graphics packet, scratch-bank claim or capacity-flush continuation. The [decoded UI plan](../../../tools/native_ui_plan.py) supplies instruction events to the translator, which preserves the original measurement and control-count continuation.

Use [AOT source-to-draw tests](../../../tests/test_native_input_prompts.py) for the original producer/measurement/draw, refused token sequences and per-invocation snapshot. The [native source tests](../../../tests/ui/test_native_prompt_source.py) exercise the added direct JP contexts without a Russian package; [icon tests](../../../tests/ui/test_native_prompt_icons.py) rasterize the emitted source rectangles at native size. These checks do not launch the game. In a disposable PLAYER profile, test unlocked Formation, Shop/Equipment, Crafting recipe/quantity, and Album lists. For example set `circle=PgDn,Space`, `cross=Caps,Backspace`, `start=F4`: expect `PGDN` and `CAPS`, both confirm aliases functional, no original Enter/P action, directional glyphs unchanged. Complete a swap, craft or playback and return to its actual menu.

### Reproduce the campaign checks

Use a fresh output directory with `AT1_ELF` pointing to the verified retail
boot ELF, `AT1_GENERATED` to its raw AOT units, and `AT1_LABEL_RPK` to the
matching RPK. No installation or writes to the original profile are needed.

```sh
export AGENT_OUT_DIR="$(mktemp -d)"
export AGENT_OBJ_DIR="$AGENT_OUT_DIR/obj"
mkdir -p "$AGENT_OBJ_DIR"
python -m pytest -q -s tests/test_native_input_prompts.py \
  tests/ui/test_native_prompt_source.py tests/ui/test_native_prompt_icons.py \
  tests/ui/test_native_caption_font.py tests/ui/test_native_help_layout.py
```

Check for skips. The first test compiles the current campaign into
`$AGENT_OUT_DIR/native-input-prompts/campaign-ui.at1ui`; the small opening
catalog does not contain every character sheet. With a copied save and
the campaign labels enabled, enter Items, switch pages, then visit both
Status pages and return to the roster. Compare 4:3 and wide using Tab and
a remapped Triangle (e.g. PageUp). Expect the page key next to the item
counter and in the footer to agree. Check the actor name against the roster
title, Critical caption, biography and preferences. Do not distribute test
packages, generated units, captures or saves.

## Confirm at the title opening

The title already accepts Start **or** Circle (`0x2d387c`, mask `0x2008`). The native Russian title caption displays the active keyboard or mouse binding for Circle, or the Start binding when Circle has no usable legend. After controller input it uses the authored Start prompt. Do not map Circle to Start globally. [SkipOpening](../../../native/at1_fastboot.cpp) recognizes the certified cold-boot title caller `0x2d37dc`, movie 35 `movie/AT_OP01.sfd`, retail ELF, readiness, 31-picture and skip-lock conditions. Only at that movie's original Start-only read (`0x14cf00`) can a fresh Circle edge supply the local Start operand. P/Start retains the original behavior elsewhere; Cross remains cancel, with Ctrl and Backspace as its default keyboard bindings. No input means no passive skip. Cleanup permits a new certified title entry; reset, warm reload, state load or replay cancels the pending context. Explicit `--skip-opening 1` skips only the first certified opening, not the title idle replay. The [opening playback tests](../../../tests/resources/test_fastboot_instrumentation.py) compare original and patched decisions. The [SDL host tests](../../../tests/ui/test_system_settings_host.py) exercise the default and remapped Start controls.

## Cursor artwork, size and visibility

[at1_cursor.hpp](../../../upstream/runtime/host/at1_cursor.hpp) creates the three window-owned SDL color cursors from artwork embedded at build time, not a second overlay or OS-wide cursor. No artwork files are needed beside the executable. If a backend cannot create a color cursor of the requested size, SDL's normal cursor is used; game startup and click coordinates are independent of this presentation resource. [SVG and RGBA assets](../../../assets/cursors/) are reproducible with [build_input_cursor.py](../../../tools/build_input_cursor.py). `PS2_CURSOR_SCALE` accepts `auto`, `100`, `150`, `200`. Auto uses a 48 px base through 900 logical client pixels high, 32 above; manual percentages use a 32 px base. Multiply by window DPI/96, choose nearest 32/48/64 (ties upward), hotspots 2/3/4 respectively on both axes. Reevaluate on resize/display/DPI changes, without moving the click position.

The cursor and prompt handlers use the same [stick and trigger thresholds](../../../upstream/runtime/core/host/controller_motion.hpp). They track movement separately because a menu may consume input before it reaches gameplay prompts. If SDL has no default cursor, the window borrows the current host cursor until release. If neither exists, it leaves cursor selection alone. Focus loss and shutdown restore the borrowed or system cursor before the window frees its artwork.

Owned mouse motion with displacement, button or wheel shows the cursor even if no widget accepts that click. Meaningful pad activity hides it; keyboard after mouse does not. Focus loss/leave clears intent and restores the default cursor outside; relative-stick mode stays hidden. No idle timer, warp, mouse grab or forced relative mode. [Native cursor resource probe](../../../tools/probe_native_cursor.py) inspects actual Win32 bitmap size and hotspot; [package check](../../../tests/test_cursor_package.py) checks source-bound artwork and the absence of loose cursor assets in a new PLAYER. Neither establishes every live screen's input behavior.
