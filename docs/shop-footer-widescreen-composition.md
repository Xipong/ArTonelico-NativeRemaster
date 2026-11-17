# Shop footer coordinate consistency

Scope: the JP retail Shop footer (`0x418500`), not the full Shop scene and not
widescreen mouse admission. Original art and all UV/color/alpha values remain.

The original footer is a seven-record composition plus a zero sentinel:
full-width 640×44 stretched background, two text records and four right-aligned
numeric records. Existing text rendering already uses the centred UI affine
`x'=80+0.75*x`. Its numerical fields previously did not, separating them from
their captions. The background intentionally remains full width; this is a
screen strip, not a 4:3 framed panel to inset.

The added numeric admission requires the full descriptor schema and exact
font resources, the original `116588→1163b0→119060` stack, either original
`11e444` direct or `13d02c` animation path, the `11e3d4→2c5570` wrapper chain,
and the Shop return `2dbc6c`. Footer pointer must equal Shop owner+73448;
owner identity/callback and synchronized buy/sell phases 3/10 are checked.
The footer must reference the template and be drawable. No global font-atlas
whitelist, shared menu transform, mouse eligibility or input state is changed.
Existing frame/movie gates still apply. Other callers retain their previous
behavior.

## Validation

`test_shop_footer_numbers.py` runs pinned original formatter/alignment/font
producer slices for all four numeric records and values 0,1,12,99,1234. Both
source-derived wrapper stack layouts and buy/sell ownership are exercised.
Only the two XYZ X coordinates per numeric glyph may change. Invalid wrapper
mode, caller, sibling schema and sentinel refuse the new transform; inactive
and movie frames retain original packets.

`test_shop_footer_panels.py` checks the original background producer remains
byte-identical and full width. It exercises the original cached text producer
at both footer text slots and the inherited guarded fallback lane. Text cache
contents and parent stack records are controlled fixtures, not a complete
Shop frame replay. Existing Shop list regression tests remain separate.

No game data or generated original source is included. These CPU packet checks
are not live-game screenshots, GPU frame tests, independent HD framebuffer
implementation or Steam Deck performance measurements. The adjacent preview
has an additional object renderer beyond its UI descriptors; it is explicitly
outside this checkpoint, and wide Shop pointer stays disabled.
