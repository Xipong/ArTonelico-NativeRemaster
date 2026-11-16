# Native PC / controller prompt icons

The source-bound help/settings, shop and equipment `IM00`/`IM01` consumers
now display actual key and button silhouettes through their existing GIF packet
path. The original source allowlist, immutable per-layout device snapshot,
measurement, descriptor checks, native packet flush and original fallback remain
unchanged. This is not a host overlay or a re-enabled direct GPU bypass.

## Visible changes

- Enter uses a return arrow; Space uses a spacebar; Backspace, Tab and Shift use
  their corresponding key symbols. Left/Right Shift retain L/R qualifiers.
- Keypad Enter remains `KPENT`, distinguishable from the main Enter binding.
- Actual configured mouse buttons use a mouse silhouette with the relevant
  button highlighted. X1/X2 retain their numbers; wheel directions use arrows.
- Xbox and Nintendo A/B legends gain a face-button outline. Nintendo's label
  versus positional policy remains unchanged; PlayStation keeps Cross/Circle.
- Other keyboard bindings remain named keycaps; unknown devices, unbound or
  unsupported labels still fall back to the original game sprite.

These reflect the **actual first configured binding**, not a guessed universal
mouse click. Connecting a mouse does not make unsupported menus clickable.
Accepted coordinate commands continue to use the existing verified native
pointer consumers. Last accepted device chooses the prompt family; idle
controller connection, mouse hover and analog jitter do not steal it.

## Preserve small strokes

The previous 32-column design emitted fractional spans directly into a 20-column
game sprite. With the GS ceil(start)/ceil(end) rule, some one-column strokes
became empty, including entire right-hand mouse edges. The rasterizer now
resolves design strokes into the original **20x22** grid before producing
disjoint spans. Thus a visible stroke survives at the original size, and each
covered pixel is written once (no accidental repeated alpha blending).
Arbitrary original sprite size, placement, native alpha and Z remain owned by
the existing packet consumer. The disabled direct-canvas oracle uses the same
geometry but is still not admitted to production rendering.

## Evidence and limits

`AT1_PROMPT_ELF=<retail ELF> python tests/test_native_prompt_icons.py` checks 20
distinct key/mouse/controller icons through the actual source-bound hook,
decodes the emitted GIF rectangles into original-size pixels, checks bounds,
packet state, original continuation and unchanged direct-path refusal.
`tests/test_host_input_lifecycle.py` additionally checks all new symbols against
the production host binding selector. Existing native prompt canvas tests cover
all six source identities and keyboard/PS/Xbox families.

The optional third argument to `native_prompt_icons_cpu` writes a PGM strip
decoded from the packets for visual inspection. It is a CPU-rendered diagnostic,
not a game screenshot. Full live Windows/game visual validation remains separate.
