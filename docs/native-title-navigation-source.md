# Title navigation source contract

The title menu is not a fixed four-button menu. Native stage initializer
`2D3A00` activates confirmation, and `2D3A48` builds a vertical list with two
to four entries. New Game (action 0) and Options (action 3) are always present.
Load (action 1) depends on the signed byte at `A7720C` being positive; the
additional entry (action 2) depends on bit 0 at `C3F917`. These are source
observations, not permission to activate those actions.

The list lives at title object+1348. Its row selection is object+2378,
its count is object+2408, and its row-to-action map starts at object+2392.
The initializer also updates the original selected/unselected label records
at `42D8F0`, with 144 bytes per visible row. Missing rows are hidden rather
than retaining a fixed screen-space target.

The focused fixture executes the pinned original initializer, common size,
cell and scroll routines, and the exact `2D3C04` selector call. Every source
availability combination and every valid row is exercised with neutral,
Up, Down, Confirm and Cancel. The title initializer enables confirmation but
not cancellation; Cancel must therefore remain neutral here, unlike an
in-game popup. The fixture stops at `2D3C0C`, before action dispatch. It does
not start a game, load a save, change options, or enter the additional mode.

This checkpoint changes tests only. It does not establish a title keyboard
lease, add pointer hit targets, or prove visual presentation. A future PC
navigation owner must bind to the actual title lifetime and completed draw,
respect the dynamic action map, and revoke on child screens and transitions.
No private executable, AOT source or game assets are published.
