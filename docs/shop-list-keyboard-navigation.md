# Source-bound Shop list keyboard navigation

This checkpoint covers only the native **buy list (phase 3)** and **sell list
(phase 10)**. It does not authorize quantity, confirmation, transaction,
progress or unknown phases; it supplies no pointer geometry.

## Source and ownership

The original world/NPC framework stage callback `2e4bd4` calls Shop `2dd488`
with return `2e4bfc`. Admission checks that callback in the current source
framework, its parent object, 16-byte callback frame, saved `13cd18` return,
source call words and shop identifier. Shop then owns a 73,584-byte stack
allocation, initialized at `2dd4f8` and retired at `2dd6c0`.

Authentication checks self/lifecycle pointers and all 17 original registered
stage init/update pairs. Its bounded framework stack blocks unknown nested
modals. The supported phase is part of the immutable binding, so a buy ACK
cannot authorize a sell image, nor can a phase change halfway through drawing
produce an admissible token.

Original draw `2dbba8..2dbd68` must have its original framework caller, object,
stack and packet owner. Only a completed draw plus successful presentation ACK
grants the existing host keyboard lease. Coordinate-independent ownership
survives widescreen/aspect fallback; no wide mouse bypass is added. Focus,
callback drift, phase changes, nested modals and teardown revoke the permit.
Unsupported Shop phases suppress hidden/background owners.

## Executed input path

The focused coordinator fixture executes the actual native buy/sell phase
handlers (`2dc1f0` and `2dcc9c`), list wrapper `2e62b0`, generic list consumer
`142294`, original selector `11e830` and list hide helper `14302c`.
Confirm/cancel produce the original next phases (4/11 or 1), without replacing
results or modifying the native pad word. These transaction/exit phases are
then explicitly denied a carried-over list lease. No purchase/sale routine or
in-game currency/inventory mutation is exercised by this fixture.

Cases cover both aspect modes, original parent ownership, all callback pairs,
no invented pointer surface, unknown phases, unknown modals, phase-specific
ACKs, focus, failed presentation, held navigation and source teardown.
Directional movement/remapping remains covered by the existing shared
selector/host tests, not claimed here as an end-to-end Shop playthrough.
Sound and unused item-preview rendering remain explicit test boundaries.

The instrumenter pins full retail ELF/unit hashes and seam words and rejects
drift or duplicate instrumentation. No game build or release package runs.
