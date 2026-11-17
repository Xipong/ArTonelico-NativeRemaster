# Source-bound Shop keyboard navigation

Supported native phases are the **Buy/Sell/Back menu (1)**, **buy/sell lists
(3/10)** **buy/sell quantity controls (6/13)** and **Yes/No prompts (7/14)**.
Transaction, progress and unknown phases remain excluded; no pointer geometry
is supplied.
Quantity admission additionally requires the native widget and numeric control
to be enabled, a positive step and a value within the native min/max range.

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
List confirm/cancel produce the original next phases (4/11 or 1), without
replacing results or modifying the pad word. Every phase transition requires a
fresh phase-bound draw ACK, including returning to an already supported menu.

The root handler `2dbfd0`, original cross-unit continuation and widget `2bec40`
exercise buy/sell selection and Back (next phases 2/9/16). Quantity handlers
`2dc5e8` / `2dcf9c` execute the actual widget `3093d4`, numeric input `11f7e4`,
increment/decrement `11fa80` / `11fb28`, and hide helper `3095e4`. Tests cover
up/down at minimum, middle and maximum values, native clamping, confirm and
cancel in both aspect modes. Quantity confirm leads to prompt phases 7/14, while cancel leads to lists
3/10. Neither can inherit the quantity ACK: each requires its own completed
draw and successful presentation. Original Yes/No handlers `2dc770` / `2dd124`
use the same native popup widget and selector. Yes selects transaction phases
8/15; No or Back selects preparation phases 5/12. These next phases remain
explicitly denied keyboard leases. The fixture stops after this phase selection
and never dispatches the transaction routines.
No purchase/sale routine or currency/inventory mutation is exercised.

Cases cover both aspect modes, original parent ownership, all callback pairs,
no invented pointer surface, unknown phases, unknown modals, phase-specific
ACKs, focus, failed presentation, held navigation and source teardown.
List directional movement/remapping remains covered by the existing shared
selector/host tests; this is not an end-to-end Shop playthrough. Quantity
up/down uses the actual native numeric handler and clamp in this fixture.
Sound and unused item-preview rendering remain explicit test boundaries.

The instrumenter pins full retail ELF/unit hashes and seam words and rejects
drift or duplicate instrumentation. No game build or release package runs.
