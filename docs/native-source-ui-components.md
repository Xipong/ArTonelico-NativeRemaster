# Shared source-UI component boundary

This is a behavior-preserving extraction, not additional screen support.
`native/at1_source_ui.hpp` owns the common retail selector and popup record layout.
It provides typed descriptions (`SelectorSpec`, `PopupSpec`) and immutable
observations (`Selection`, `Popup`) instead of repeating offsets and validation
loops in screen-specific code.

The component has no CPU hooks, frame clock, input queue, renderer, application
settings, or writes to game memory. It cannot authorize input or publish a
presentation. It checks a bounded memory view and returns data or failure.

## Existing users migrated

- Title menu selector and the same selector's Extra-parent qualification.
- Extra popup header, label records and selected row.
- Reyvateil actor popup and nested options popup, including already-supported
  root/options/stage-4 owners.

Resource/label identities remain supplied by each existing source descriptor.
Dynamic availability, original actor mapping, constructor/caller/stack identity,
framework generation, phase/fade/image visibility and presentation ACK remain
with their existing owners. No new owner, input action, phase or fallback is
admitted. In particular, unqualified Reyvateil stages 2/3/5 stay closed.

## Modifying the component

The selector's dimensions, selected cell, flags and per-cell state now have one
implementation. Popup header and label-record decoding build on that selector.
Screen-specific semantics do not need to know those shared offsets. Changing
source identity or admission policy still requires its own evidence; changing
this component is not a bypass for that boundary.

The runtime mirror is byte-identical. Desktop adapter receipts include the
header, and Windows staging copies it into `runtime/include`, so a runtime
cannot silently compile against an old or missing component definition.

## Regression scope

A standalone ASan/UBSan test compares the extracted predicates against frozen
legacy predicates for 45,059 positive, single-bit-mutation and truncated-view
cases. Additional invalid address/dimension cases check bounded failure. The
full existing coordinator/composition/producer-contract fixtures execute the
original handlers and verify old owner/lifetime/ACK behavior. These checks do
not claim live-game pixel validation or new interaction coverage.
