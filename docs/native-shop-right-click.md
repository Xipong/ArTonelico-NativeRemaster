# Source-owned Shop right-click cancellation

Right click cancels the currently presented, source-owned Shop surface in
4:3 mode. Supported phases are root Buy/Sell (1), buy/sell browsing (3/10),
quantity (6/13), and Yes/No confirmation (7/14). This does not add a global
back button or bypass the original game's cancellation-enable flags.

The event requires a successful presentation ACK, matching viewport and
current source framework lifetime/phase, focus, and an unexpired snapshot.
Changes to labels/results, item mappings, quantity/price or selector state
invalidate it. Native keyboard/controller input has priority. Cancel never
executes the focus setter, rewrites global pad RAM, accepts a transaction or
changes the selected row itself.

## Exact original reads

The ordinary selector checks confirmation and cancellation using **different
loads**. Supplying 0x4000 at confirmation read `11e870` is insufficient: the
following original AND masks it to 0x2000. This checkpoint adds a separately
pinned read observer at `11e900`, retaining the original AND 0x4000 and all
subsequent native cancellation logic. Only a matching Shop cancellation lease
is visible there. The earlier confirmation read leaves that lease intact;
the cancel read consumes it once. Other owners return the original operand.

Browse uses its original `142294` selector with the completed list snapshot.
The two-choice widget uses its source-bound `2bec40` call and exact root/buy/
sell return witness. Quantity reuses the already bounded original `11f7e4`
numeric-read scope, requiring cancellation flag16, then clears the operand at
its original return. Original consumers select the original parent phase:
root→16, browsing→1, quantity→3/10, Yes/No→5/12.

## Validation and limits

Production coordinator/bridge tests run original source draw, ACK, selector
and stage handlers. They cover all supported phases, stale source/environment,
native arbitration, unchanged focus/quantity/global pad and existing click,
wheel, setter ABI and fatal-partial-execution regressions. Instrumentation
checks require exactly one cancel observer in `11e8f0..11e934`, preserve the
mask, reject altered source and retain the six separately scoped numeric reads.

Tests stop at native phase changes; purchase/sale initializers are not executed.
No user saves, game assets or generated original source are published. This is
isolated CPU/source acceptance, not a live game or GPU acceptance result.
Widescreen Shop mouse remains disabled pending complete preview-object layout
and clipping proof.
