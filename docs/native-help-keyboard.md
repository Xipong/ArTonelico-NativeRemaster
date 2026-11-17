# Source-bound Help keyboard

The original Help menu (main ID 10) uses a heap allocation, not a stack-shaped
widget guess. Entry 2cd268 must come from main return 2bf404; allocation result
2cd280 must be the original aligned, in-range 9840-byte object at that wrapper's
stack/return. Initialization 2cd2fc validates its object identity and draw
callback. Ownership ends at 2cd308 before the original free, even if the heap
bytes remain unchanged.

The descriptor pins lifecycle 2ccad0/2ccbec/2ccc00/2ccc08 and two exact stage
pairs 2cce10/2ccecc and 2ccf7c/2cd160. The root framework is wrapperSP-16, caller
2cd308, initial/current stage 0. Its sole admitted child is initial/current
stage 1, caller 2ccf34, rootSP-64 (48-byte framework plus 16-byte callback), with
saved callback/framework returns at childSP+8 and childSP-16. Unknown recursion
and source drift fail closed.

Draw 2ccc08 through 2ccdfc authenticates object r16, saved callback return at
frame+16, and immutable phase identity before issuing a presentable source
snapshot. Only a successful presentation ACK grants the existing keyboard
policy. Focus changes and child entry/exit require fresh ACK. Wide projection
fallback does not invalidate this coordinate-free lease; pointer remains off.

The focused native fixture executes the entire original root neutral/cancel
handler and entire child cancel handler, including both original selectors and
native list hide/fade. No synthetic input result or game-data replacement is
used. This is not visual Help acceptance or a full game run.

## Composition with System

Production `build_windows.py` applies menu keyboard before UI/System. Help shares
unit0073 but ends at 2cd320, before the System bodies. The complete original
unit remains SHA-pinned before keyboard instrumentation. Composition tests then
run System's complete-body/dispatch validator and compare every System body in
unit0073 byte-for-byte. No System source guard is relaxed.
