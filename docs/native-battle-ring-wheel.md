# Battle command ring: source-owned mouse wheel

The wheel can rotate the settled command ring while the pointer is over its
source-proven Attack icon or label. It does not confirm a command, select a target,
invoke a checked focus setter, or write global controller state. Wide battle mouse
admission is still disabled.

The original constructor and full update matter: the ring first reads direction
for its animation, then the generic selector reads a horizontal pressed edge.
A held button alone waits for the original repeat delay. The bridge supplies only
local operands at the four pinned reads: `2B9DC0/2B9DDC` for animation direction and
`11EDF4/11EE34` for the one-shot edge. Original `11EFBC` navigation and `2BA9E4`
phase refresh remain responsible for selection, wrapping and animation.

An early `2B9DA8` hook consumes only a wheel command at the front of the queue;
a valid click or cancel stays queued for its established handler. Exact actor,
turn, ring list, selected ordinal, flags, settled phase, original speed, stack,
caller, focus, viewport and immutable presentation ACK are checked again before
consumption. Native controller input wins. Navigation retires pointer images and
queued actions without revoking the authenticated keyboard lease or consuming the
battle turn generation. Another wheel action requires a fresh rendered ACK.

CPU-only regressions execute original constructors and selector/update functions,
compare held-only versus pressed-edge input, exercise both directions and native
animation settling, and run the production ACK/queue/coordinator route. Source
geometry is the existing projected packet fixture, not a live renderer or GPU
acceptance test. No attacks, game assets, compiled retail source or saves are
published. This is not evidence of full battle-menu or wide-mode completion.
