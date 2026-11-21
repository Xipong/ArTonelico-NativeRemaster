# Indexed PNG editing and native rebind

`python tools/edit_indexed_tim2.py export --baseline original.tm2 --output edit.png`
creates an indexed (P-mode) PNG using Pillow (also used by the existing
localization tools). Edit its pixel indices in a palette-preserving
editor, retain the embedded baseline SHA text field, palette and transparency,
then run:

```
python tools/edit_indexed_tim2.py import --baseline original.tm2 --png edit.png --output changed.tm2
python tools/edit_native_resources.py --blob baseline.at1res --receipt baseline.json --profile config/native-resource-profile.json --replace 0=changed.tm2 --output fresh-edited-package
```

The second step is the existing explicit edit/rebind producer. Follow [the package selection and rebuild steps](../resources/native-resource-manifests.md); the selected receipt/generated header must still be built into the runtime. This is not hot
reload, a new game feature, or authorization to bypass compiled admission.
By default the PNG is not accepted if an editor converts it to RGBA, changes dimensions,
changes the palette or transparency, or has a mismatched binding field. If a normal indexed
editor save strips the PNG text field, import refuses by default with an
actionable message. Compute/retain the digest of the original TIM2 and supply
`--confirm-baseline-sha256 SHA` explicitly to import that unmarked image. This
never overrides a present mismatched marker or changes runtime authority.
For an ordinary editor save, obtain that digest from the retained original (the
command is Python, not a platform-specific shell hash utility):

```
python -c "import hashlib,pathlib,sys; print(hashlib.sha256(pathlib.Path(sys.argv[1]).read_bytes()).hexdigest())" original.tm2
python tools/edit_indexed_tim2.py import --baseline original.tm2 --png edited.png --confirm-baseline-sha256 COPY_THE_PRINTED_DIGEST --output changed.tm2
```

This digest identifies the explicitly supplied baseline; it is not a signature
or authorization to run the modified resource. There
is deliberately no implicit quantization or colour-to-index matching. Duplicate
palette colours retain their distinct indices. No-op roundtrip preserves every
original TIM2 byte; a default-mode edit changes only packed image indices.

Supported layout is narrow: TIM2 v3/v4, alignment zero, one picture, 48-byte
picture header, picture format zero, one mip, image type 4/5, CLUT type 3/131,
exact 16/256-entry RGBA32 palette, exact image length and no padding/trailing
bytes. PSMT4 packs even pixel counts low nibble then high nibble. CSM1's
256-colour bit-3/bit-4 exchange is distinct from pixel packing; sequential
palettes are not exchanged. Unknown layouts, banks, extended headers, mips,
animation and out-of-range indices are rejected, not heuristically unswizzled.
The shared byte-only TIM2 inspector is reused; existing localization decoding
is unchanged and has supported-layout parity tests.

PNG RGB and transparency are baseline-derived views. Transparency uses the
existing preview convention `min(255, raw_alpha * 2)`. Import compares that
view exactly (equivalent omitted trailing opaque tRNS entries are normalized) but never inverses it. Original raw CLUT is unchanged in default mode. Raw alpha values, including values
above 128, all headers and TEX0/TEX1 bytes remain unchanged in both modes. This is not a claim
that a PNG reproduces the game's GS blending. The generic source TIM2 consumer
derives image/CLUT transfer formats from picture type fields; arbitrary TEX0
values are not treated as a general swizzle certificate or forced to zero.

Inputs are bounded before pixel decoding; output publication uses existing
Linux/WSL no-follow/no-replace primitives and never overwrites a baseline or
existing output. Failed temporary files may be retained, never destructively
cleaned by path. Windows filesystem execution is unsupported here. Private
AT_BATTLE evidence checks original-oracle bytes, PNG no-op/index edit, existing
native-disc/reference equality, edit producer and generated-header Session
admission/prepare/finish. It does not establish live battle scene or GPU output.
No original imagery, disc, ELF or generated retail AOT is repository content.


## Explicit RGB palette editing

To recolour an indexed sprite or label, keep its palette entry identities and
transparency, then import with:

```
python tools/edit_indexed_tim2.py import --baseline original.tm2 --png recoloured.png --allow-palette-rgb --output recoloured.tm2
```

Use the same `edit_native_resources.py --replace` rebind step above. If the
editor dropped the baseline marker, also supply `--confirm-baseline-sha256`.
The flag permits RGB edits to real CLUT entries only. It does not permit RGBA
conversion, palette quantization, changed alpha, dimensions or unknown layouts.
Palette sorting/reordering is not repaired: entries are identified by index, not
colour. Duplicate colours remain distinct entries, and pixel-index edits may be
combined with recolouring. For 4-bit TIM2, the PNG's unused entries 16–255 must
remain unchanged; they are not an additional palette bank.

Import maps logical PNG entries back to physical TIM2 CLUT entries, including
the 256-colour CSM1 bit exchange. It writes only their three RGB bytes; every raw
alpha byte is copied unchanged, never reconstructed from the lossy PNG alpha
preview. With no RGB changes this mode is also byte-exact. Tests cover every
entry in both supported palette orders and bit depths, unchanged raw alpha,
duplicate RGB entries, refusal boundaries and private AT_BATTLE rebind/Session
admission. These are not live game/GPU visual acceptance tests.
