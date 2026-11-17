# Source-bound Title Extra keyboard owner

This adds a keyboard-only owner for the seven-entry Extra root menu.
It does not enable mouse geometry or claim native support for all seven
child viewers. Private source/assets are not shipped.

## Admission and lifetime

Entry `2D438C` is admitted only for return `2D3D0C`, while the separately
tracked Title is suspended on native action 2. The title object's original
callback/stage descriptors, current and initialized phase, saved return
chain, dynamic availability map, selector dimensions and chosen action are
rechecked. The child entry stack is exactly title object minus 80 bytes.

The Extra frame is 2608 bytes with saved caller at +2592. Its own one-stage
framework must be the second tracked frame, with caller `2D43F4` and exact
original lifecycle/stage callbacks. Root phase, initialized phase, active
framework count, resource `895E30`, seven-row popup dimensions, selection,
seven original label pointers, cell records and selector enabled flags are
validated before admission. The Extra generation is distinct from Title.

Draw begins at `2D4168`; only `2D41B4`, after all original draw calls, can
seal the same immutable binding. The completion checks the actual adjusted
r16 (owner+1452), 32-byte draw callback frame and saved return `13CD50`.
Presentation ACK is required. Keyboard ownership is independent of aspect;
no pointer coordinates are published.

At native result 1 at `2D42B4`, the root lease is revoked before dispatching
any viewer, including viewers not using the common framework. Only the exact
matching callback return `2D4378` clears suspension, requiring a fresh draw
and ACK. Unknown nested frameworks, source drift, focus loss and wrapper
teardown cannot borrow or retain the parent lease. The existing Title Load,
PC page and in-game input paths remain separate.

## Validation boundary

The shared fixture executes the original Extra initializer and selector,
then exercises lifecycle and completed/partial presentation ACKs in both
aspect modes, malformed source identities, parent action changes, nested
child suspension, focus and teardown. It never dispatches the seven viewer
functions or changes user save files. Full visual gameplay remains untested.
