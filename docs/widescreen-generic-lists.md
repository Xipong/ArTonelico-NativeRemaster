# Source-bound generic-list widescreen composition

The JP retail generic Items/Recipe templates (mode 3 at `4207b0`, mode 4
at `41f070`) mix seven packet-producing operations. Moving only selection
bars would leave frame, icons, quantities and scrollbar inconsistent with
already-centered type-15 text. The new generation covers that composition:

- type 14 background: nine-patch and its tenth fill resource;
- type 5 track/separators: both final XYZ stores in `115a28`;
- type 0 scrollbar caps and descriptor-scoped row icons;
- type 26 thumb and type 25 highlight: caps and stretched fills;
- type 15 text: existing cached/fallback glyph producer transform;
- type 20 quantities and mode-4 extra numbers: both final XYZ stores in `119a94`.

All endpoints use `floor((3*X+32768)/4)` on packed low-16-bit GS X only.
Y/Z, UV, colors, textures and original art remain unchanged. This is UI
composition, not an independent native-resolution framebuffer.

## Scope and source authentication

Exact ELF SHA-256, instruction witnesses and entire generated unit hashes are
required. The alternate digit atlas is shared: **there is no global `40ce90`
whitelist**. Type 20 sets alignment 1, selecting the right-aligned `11a870` wrapper.
Numeric admission checks saved returns `119a88`, `11a8f4`, `11ba08`,
`118248` at offsets 4216, 4224, 4296, 4336 and the saved descriptor at 4280.
The leaf's saved r21 is a string pointer, so it must not be used as a descriptor. Only the
ten type-20 slots per mode, plus mode-4's ten extra slots, qualify.

Dynamic icons check `114a70` / `118b90` at stack offsets 48 / 80, the exact
row descriptor saved at 40, and the current signed sprite index. Unknown
callers, descriptors, malformed stacks and mismatched resources remain intact.
These are exact source call frames, not a stack search or an ambient producer
flag that could leak across an AOT yield.

The new Cpu-taking panel overload also admits the exact decorative records
from these templates. Existing generated units still use the old overload
and preserve their old behavior: adding a newer runtime alone must not apply
half of this composition. Regenerate all pinned widescreen units together.
The UI observer authenticates known old/new wrappers in its hash view while
retaining actual transformed stores. This also fixes the prior scaled-meter
observer rejection when wide generation preceded UI instrumentation.

## Validation and boundaries

Run `tests/test_generic_widescreen.py` with `AT1_RETAIL_ELF`,
`AT1_GENERATED_DIR` (text-instrumented pinned input), and optionally
`AT1_RUNTIME_INCLUDE` / `CXX`. It checks retail template slots and instruction
words, all 15 producer seams, exact unit-drift refusal, UI observer composition,
and the CPU geometry fixture under ASan/UBSan. The numeric admission test
executes all four pinned source prologues to construct actual saved frames;
it does not assume the leaf's saved r21 still contains the descriptor. The fixture checks all 589,824
main-menu packed-X cases, sampled full-domain generic endpoints, every icon/
number slot, caller/descriptor corruption and inactive/movie behavior.
Generated units 0005 and 0006 also pass Clang 19 syntax-only checking.

This does not claim a full-game screenshot, runtime scroll/clipping acceptance,
GPU timing, or Steam Deck performance. Items/Recipe wide mouse admission now additionally requires actual emitted
row endpoints and a matching immutable presentation ACK; see
[widescreen-list-pointer.md](widescreen-list-pointer.md). Keyboard admission
remains independent of pointer geometry.
No game build, retail binary, generated private unit, or game asset is published.

The downstream name and baked-label validators now invert all four exact
current UI observer insertions and replay them byte-for-byte. The wide inverse
for units 0005/0006 requires every expected wrapper and the complete original
unit hash. Both wide and nonwide UI -> name snapshot -> label predecessor
chains are regression-tested; fresh inventories cannot bless unknown producers.
This repairs a pre-existing observer/name mismatch as well as accommodating
the new alternate-number seams without weakening source authentication.
