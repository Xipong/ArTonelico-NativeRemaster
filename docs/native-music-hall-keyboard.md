# Music Hall keyboard ownership

Music Hall has its own source-bound keyboard lease. This does not invent a mouse
surface or replace native music selection/playback.

## Origin and lifecycle

Only the title's Extra action, then Extra row 6, admits the wrapper at `2D6BDC`
with return `2D435C`. Its 4768-byte allocation is exactly 64 bytes below the
live Extra object. The Extra callback return and both parent framework identities
are checked continuously. Cards' different wrapper and mode remain separate.

The Music Hall framework has one stage: initializer `2D6A04`, update `2D6B54`,
draw `2D699C`. Allocation, ready, destruction, saved return, callbacks, stage,
framework depth and scope are independently checked. Unknown nested frameworks
suspend input, rather than inheriting Music Hall or Extra's keyboard lease.

At initializer completion `2D6B44`, the callback's first-entry return `13CCA4`
or phase-reinitialization return `13CCDC` is required. The update return `13CD18`
is not accepted here. The exact compacted source indices, label pointers and
track IDs are retained, not hashed. Later availability, map, labels, command
IDs, the actual displayed label-array pointer (`G+36`), one-column shape
(`G+28`) and selector bounds must match. Style index 7 resolves through the
original table to template `434CA0` and ten visible rows, not seven. Same-count changes cannot reuse an ACK.
An empty list is fail-closed; no empty-list navigation is claimed.

Only draw completion `2D69F0`, after the original list and renderer, collects a
presentation identity. A matching presentation ACK grants keyboard navigation.
Wide/aspect fallback can retain this keyboard-only lease, but never a pointer
surface. Focus loss, source changes, reinitialization and teardown require a
fresh complete draw/ACK.

## Validation and limits

The shared fixture uses the existing original Music Hall map initializer and
indexed-list initialization/activation prefixes. The original table-selecting
constructor and label-pointer assignments also execute, stopping before layout;
the constructor's initializer call is a no-op boundary because its tested prefix
has already run. It executes neutral, Up, Down,
Confirm and Cancel through the original update. `148B84` is capture-only: tests
neither open nor play audio. The 99-entry table's track ID is used, never its
row ordinal. Runtime keeps the original playback code unchanged.

Lifetime tests cover both aspect modes, rejected origin, partial draw, source
field changes, track replacement, same-count unlock changes, reinitialization,
unknown nested child, focus loss and destruction. The existing Title, Extra,
Cards, Shop, Save and other owner regression suite remains part of the check.
This is focused source/native validation, not a full live-game acceptance run.
