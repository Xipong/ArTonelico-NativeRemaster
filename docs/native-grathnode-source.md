# Grathnode encyclopedia: original routing qualification

Extra row 3 calls the original 2D685C wrapper, with a 27,920-byte object and
saved return at +27,904. The wrapper binds constructor 2D658C, destructor
2D6620, draw 2D663C, stage initializer 2D66B4 and update 2D66F0. This checkpoint
executes the complete constructor, stage initializer, update and draw callbacks
from the pinned private AOT source. Generated game instructions are never
published.

The source separates the category widget (+1036), item list (+2192), detail
panel (+24880), heading (+27472) and explanatory label (+27780). Category changes
rebuild the list through 31BF00 with group 16, category + 9 and mode 3, clear its
bit-57 state and reset layout values. Initial population differs from switching
an already selected category: only the latter invokes the list activation call.
The selected signed entry is read from the original list mapping at +22608 and
sent to the detail panel only when it changes. Result 2 from the original list
widget becomes the outer return 1; other results remain -1.

The authored fixture checks 768 combinations of category value, prior category,
selected row, list result and changed/unchanged detail. Category/list widget
updates are explicit captured boundaries: these are routing cases, not 768
proven keyboard movements or claims that every synthetic row exists in retail
data. Construction, activation, call arguments, actual return values and stack
restoration are checked. No item application, save writes or resource loading
is executed.

The complete draw callback runs the background, heading, explanatory label,
category, list and detail calls in source order. Rendering endpoints are
capture-only. A future runtime owner must qualify the complete source lifetime
and coherent category/list/detail draw before presentation ACK; this fixture
does not itself add an owner, admit host input, or prove GPU pixels.

The test uses actual runtime CPU/memory/MMI helpers with ASan and UBSan, plus a
whole-unit source-drift refusal. LSan alone is disabled in the managed debugger.
No private asset table, generated instruction source or user save is committed.
