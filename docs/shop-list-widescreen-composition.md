# Source-scoped Shop list widescreen composition

This checkpoint covers the original mode-5 list at template `0x429510`, not the
entire Shop screen. Native Shop mouse remains disabled in widescreen. Preview
`0x31dbc4` and detail/footer `0x2c5570` are separate draw owners; their overlap and
final presented-frame/ACK geometry still need separate certification.

## Complete list coverage

The pinned JP template contains 77 records plus its terminator: 22 type-0 icons,
13 type-5 stretched decorations, five type-11 highlights, one type-14 outer frame,
20 type-15 text records, 15 type-20 numeric fields and one type-26 vertical strip.
Existing decoration transforms already cover the outer frame, scrollbar and
separators. Existing cached/fallback text transforms cover type-15 glyphs.
The missing pieces were Shop-specific icons, numbers and highlight frames.
Adding only a highlight or a pointer offset would not have aligned the list.

The new admission uses the descriptor, not a global resource/atlas whitelist.
It verifies the complete 77-record type schema, terminator, outer frame dimensions,
mode-5 widget shape, Shop owner/current initialized phase 3 or 10, and the exact
original caller chain. `0x142338` has two different traversal frames:

- `0x116420` draws prefix/row ranges, saving 64 bytes and returning through
  `0x1425c8`, `0x142658` or `0x1426b8`.
- `0x1163b0` draws the tail, saving 48 bytes and returning through `0x1425fc`.

The descriptor index must belong to the corresponding prefix, row or tail range.
Both paths retain `0x14278c`, `0x2e62e4` and the appropriate buy/sell caller.
Type-0 leaf guards recover the descriptor through its actual wrapper frames.
Type-11 covers unscaled caps, scaled fills and direct tiled nine-patch packets,
including the centre (unlike type-14). Numeric guards recover the right-aligned
type-20 descriptor from the actual font wrapper's saved register.

Only final packet X coordinates receive `x'=80+3*x/4`; existing inherited
families are not transformed again. UV, Y/Z, colour and packet size stay intact.
Wrong source/caller/mode/schema retains the former path, rather than broadening
unrelated UI. Existing historical decoration/text transforms are not removed by
this checkpoint. No gameplay data, font artwork, pointer admission or input
consumer changes are introduced.

## Focused validation

`test_shop_panels.py` executes the pinned original packet-producing routines for
all 42 non-text/non-numeric descriptors, including original frame, vertical strip,
stretched decorations and icons. It also exercises the inherited cached glyph
and missing-cache fallback packet paths. `test_shop_numbers.py` executes the
original numeric formatter/alignment/font packet chain for all 15 number fields
and several values. Buy/sell phases, active/inactive/movie state, wrong caller,
wrong mode, changed sibling type and terminator are covered. Parent stack records
are explicit source-derived fixtures, not a live Shop execution. Residency/state
boundaries are controlled stubs; this is not a GPU or whole-scene replay.

The existing party-panel and party-number tests remain regressions for the
shared dispatcher. Run with `AT1_WIDE_GENERATED`, pinned `AT1_ELF`,
`AT1_SYSTEM_MENU_SANITIZE=1`, and `ASAN_OPTIONS=detect_leaks=0:halt_on_error=1`.
No game assets or extracted/generated game source are distributed.
