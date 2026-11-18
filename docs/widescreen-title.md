# Authored title artwork in the wide viewport

The retail title uses two hand-composed five-tile artwork layers, a small
foreground decoration, and either the Press Start group or the dynamic
New Game / Load / Extra / Options selector. The old wide path stretched these
screen-space sprites by 4/3; the world camera patches cannot correct them.

The title now keeps its authored 4:3 proportions inside the 16:9 viewport. Its
original `[55,585]` artwork span maps to `[121.25,518.75]` in the 640-unit
logical output. Both endpoints of every title sprite use `x' = 80 + 0.75*x`, so
neighboring tiles still meet and the selector and decoration keep their alignment
with the artwork. This is safe-area composition, not a wider title illustration
or a frame-wide change of display aspect. There is no new art beyond the original
edges. Supported gameplay camera paths still use [Hor+ projection](widescreen-research.md).

## Exact scope

The admission in `native/at1_widescreen.cpp` uses the title draw at `0x2d3504`
and the title-background draw at `0x2d36f4`. It binds the actual type-0 record
in the two five-record lists at `0x42d710` / `0x42d5f0`, or the widget lists at
`0x42db60` / `0x42d830` / `0x42d8f0`, to the matching saved call chain and sprite
index. Child-menu content is not changed; only the shared title background
pass is covered there. An unrelated use of the same artist asset does not
qualify. Existing final XYZ stores `0x1149ac` and `0x114a00` are reused, so the
AOT instrumentation and input hooks are unchanged.

Wide composition changes only the low 16-bit X at each of those stores. It
writes no guest widget state or selection coordinates and adds no title click
route; the [title keyboard lease](native-title-keyboard.md) and other menus'
click mapping remain unchanged. Disabled 4:3 and already-tagged ordinary FMV
frames retain original XYZ. A movie marker after transformed UI retains the
existing `unsupported_mixed` treatment, not a new movie fallback.

## Offscreen regression

`tests/test_widescreen_title.py` uses the exact retail ELF and either a pinned
text-stage `AT1_WIDE_GENERATED` or the production-seeded raw `AT1_GENERATED`
(e.g. `tests/run_portable.py --compiler g++ --aot --suite test_widescreen_title.py`
under `agent-storage run`). It executes the actual AOT title callbacks, widget
setup, menu row initializer, list traversal and sprite packet stores. Active
widget animation state is seeded; DMA/texture/cache and the child wait are
fixture boundaries, not visual output. The ASan/UBSan run compares the complete
produced packets, title state, row records and CPU across Press Start, all 12
availability/selection combinations, and the child-background path. It also
checks 4:3 and FMV pass-through, late mixed frames, and a foreign caller using
the same title assets. The unmodified widescreen implementation failed the
same sprite-width check. This proves offscreen packet geometry, not a new
GPU screenshot, a full child menu, or live gameplay acceptance.
