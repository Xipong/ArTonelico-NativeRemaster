# Complete mode-0 Items target-card composition

This checkpoint fixes the remaining horizontal misalignment inside the original
Items target cards when the existing widescreen compositor is enabled. It keeps
the original artwork, UVs, colours, Z values, numeric font atlases, alignment,
bar interpolation, and game-owned data. It is not a new independent framebuffer,
HD texture replacement, or a claim of GPU/Steam Deck acceptance.

## Scope and complete composition

The 14 copied records of template `418230` comprise one type-14 frame/shadow,
seven type-0 icons/labels, one type-15 name, four type-20/21 numerical fields,
and one type-42 bar. The existing frame and text transforms are retained;
new source-scoped wrappers compose the icons, right/centre aligned numbers,
and both bar strip branches with exactly the same final-X map.

The source chain must be Items target `327d34 -> 2c22d4 -> 2c18f4 -> 2c09b8 ->
1163f4`. The card is recovered from the list wrapper's saved register, not a
static descriptor address or a shared texture ID. The live descriptor must be
one of its 14 copied records, with every record type and the terminator checked,
an active visible actor,
mode 0, and the original frame dimensions. Bounds are checked before RAM reads.
Mode 5, which adds a separate animated overlay, is not admitted. Other caller
paths retain their previous behavior rather than gaining a partial transform.

Type 20 uses the original right-alignment wrapper; type 21 uses the distinct
centre-alignment wrapper. Both numeric glyph endpoints are transformed after
the original font metrics and rounding. Type 42 transforms the final solid
foreground/background packet endpoints, not its input values or interpolation.
Original mode-0 initialization leaves its extra numerical-overlay flag off.

New generated wrappers are distinct from prior generation methods. Old AOT
output retains its prior behavior. The complete generator requires the pinned
unit 0003 alongside the existing units and authenticates their whole hashes;
the new bar stage leaves its colour store untouched. UI, recipe, name and
texture-label predecessor checks invert only the exact supported wrappers.

## Validation and limits

Private-retail-input CPU fixtures (GCC ASan/UBSan):

- `test_party_panels.py`: all seven copied icons; actual type-14 initialization,
  fill/shadow and frame packets; inherited cached-name packets and fallback-X
  guard. All non-X packet data is compared exactly.
- `test_party_numbers.py`: original type-20/type-21 descriptor preparation,
  both alignment wrappers, glyph parsing/width/packet producers and original
  float-to-integer helpers. Four numeric fields and multiple digit lengths.
  Formatting/string-length and GS state services are explicit test boundaries,
  not game execution or texture residency validation.
- `test_party_bar_widescreen.py`: original type-42 initialization, style, update,
  colour conversion and complete foreground/background packets for seven HP
  values, including zero, maximum and an out-of-range value. The original
  reversed background endpoints in the latter case are preserved.
- Caller/mode refusal, inactive/movie frames, source-drift rejection, complete
  instrumenter composition, and existing category/list packet regressions.

The fixtures supply the outer Items/grid caller frames; original producers
execute the inner frame and packet arithmetic. This does not prove a live
screen capture. No generated retail source or game assets are committed.

Mouse admission is deliberately separate. The subsequent
[widescreen target adapter](native-items-target-wide.md) requires immutable
per-frame emitted geometry, completed-card/grid witnesses, presentation ACK,
actual aspect and viewport revision before original target selection. This
rendering transform alone does not bypass that gate.

