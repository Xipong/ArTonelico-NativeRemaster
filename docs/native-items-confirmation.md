# Native Items confirmation input

The exact JP retail Items phase-1 confirmation is a separate input owner. It is
nested inside the phase-0 item handler: dispatcher depth 2, saved parent phase 0.
The hidden inventory list and category tabs cannot receive its click or keyboard
lease. Unsupported child windows, opening animation, phase transitions and errors
remain closed rather than falling through to the parent.

The original two-option widget at owner+28224 uses template 0x417c30. The bridge
captures both actual type-25 background packets through the original widget and
renderer call frames, retaining item identity, source layout, selector state and
render token. Only a successfully presented frame admits pointer input. Wide
pointer input remains off until the whole confirmation panel has a composition
proof; source-owned keyboard input is independent of that pointer gate.

Before original input wrapper 0x2bec40, a checked kernel helper invokes the
original vertical selector move 0x11efbc. It never writes an item ID, inventory
quantity or effect result. It preserves the native CPU ABI apart from charged
budget. The scoped one-shot confirm operand is consumed only by the matching
original selector read. Original 0x2c5204 then handles Yes/No and invokes its own
item consumer. Native input, stale ACK, focus/viewport change, nested-owner drift,
changed item or changed selected option invalidate pending pointer confirmation.

The original move is bounded to 192 instructions and must remain in the same
running native thread. Partial execution is fatal, not silently rolled back.

## Targeted evidence

- `test_items_confirmation.py`: original widget/template iteration and geometry
  producers, two source options and changed-item refusal. Color, template bounds
  and label customization are controlled endpoints, not a live renderer test.
- `test_items_confirmation_kernel.py`: original vertical selector execution,
  full ABI, non-mutating guard refusals and fatal partial-call cases.
- `test_items_confirmation_desktop.py`: original draw, presentation ACK, original
  selector and Yes/No consumer with production coordinator/kernel; the final
  inventory consumer is a recording endpoint, not a full-game effect simulation.

Use the exact private `AT1_ELF` and `AT1_SYSTEM_MENU_GENERATED` sources. Tests run
with ASan/UBSan. This is not a claim that all target-selection windows are complete
or that live game/GPU/Windows acceptance has passed.
