# Cards keyboard ownership from Title Extra

The existing in-game Cards path remains mode 0, caller `2C6D64`, and its
original main-menu stack chain. Title Extra has a separate source origin:
`2D42F4` calls `2C6D70`, which passes mode 1 to `2C6C6C`, returning at
`2C6D80`. Accepting mode 1 alone is insufficient.

The Extra origin requires the live, suspended Title -> Extra chain, Extra
row 0, exact popup records, and saved caller `2D42FC`. The Cards entry stack
is Extra object minus 80 bytes (framework48 + callback16 + wrapper16).
The Extra callback return at entry+24 must be `13CD18`. The Cards allocation
and saved wrapper return are rechecked before its framework is admitted.

The Cards framework root is tracked at index 2, after Title and Extra.
Its existing four nested browsing phases are admitted only at the exact
original callback/frame chain. Unknown deeper frameworks remain closed.
The keyboard presentation identity distinguishes the Extra origin from the
in-game origin; completed draw and presentation ACK are still mandatory.
The suspended Extra parent cannot receive the child's input or reuse its ACK.

Focused fixtures retain the existing in-game tests and exercise the Extra
root, original navigation/cancel handlers, all four original child cancel
handlers, forged entry origins, source mutations, child return and teardown
in both aspect modes. They do not dispatch a game/save loader, confirm game
mutations, or publish private assets. Pointer geometry is not enabled.
