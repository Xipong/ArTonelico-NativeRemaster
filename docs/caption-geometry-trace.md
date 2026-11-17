# Opt-in caption geometry trace

Set `PS2_AT1_TEXT_GEOMETRY_TRACE=1` in the process environment before starting
the usual game launcher. Preserve the existing native-caption/package options;
this diagnostic does not enable caption replacement. Capture the process's
standard-error log. PowerShell environment setup is:

```powershell
$env:PS2_AT1_TEXT_GEOMETRY_TRACE = '1'
```

After reproducing the issue, remove it for subsequent launches:

```powershell
Remove-Item Env:PS2_AT1_TEXT_GEOMETRY_TRACE
```

Look for `[at1-caption-geometry]`. Each record identifies `menu`, `battle-name`
or `battle-command`, the authenticated widget/sprite addresses and selected
index, expected original sprite bounds, actual final packet bounds, proposed
native canvas origin/dimensions, and the measured X/Y scale ratio.

`expected16`, `actual16`, and `canvas16` use the GS 1/16-pixel coordinate domain.
For logical source pixels, divide by 16 and subtract (1728,1824) from positions.
`canvas_size` is in logical source pixels. These are not final window or QHD/4K
pixels. `scale` measures packet width/height relative to expected source bounds;
a translation is visible by comparing origins. This lets a 0.75 widescreen
transform be distinguished from an ordinary shifted anchor.

Outcomes:
- `packet-mismatch`: native replacement was refused by the existing exact
  geometry guard; original rendering continues.
- `layout-refused`: source geometry matched but the native caption could not
  fit/render; original rendering continues. Zero canvas dimensions indicate an
  unavailable prepared canvas, not a successful empty draw.
- `prepared`: native canvas construction succeeded. This is **not** proof that
  DMA, GPU acceptance, presentation, or a visually correct final frame occurred.

The trace is off by default. It changes no geometry, fallback, tint, or renderer
selection. It emits at most 128 records per process and only once per
(source, widget, sprite, outcome), so animated positions do not flood the log.
Restart to capture a later first occurrence. The EE thread owns this logger.
It records no text contents, glyphs, textures, PCM, guest byte dumps, or game
resources. There are no new file writers or repository game assets.

Coverage is deliberately limited to source-admitted texture captions reaching
the final geometry guard. Earlier provenance refusals, dialogue/UI glyph paths,
and native PC settings are not covered. An absent record does not prove that
text was aligned or even reached this renderer.

Validation: `python tests/test_caption_geometry.py` checks the logger under
ASan/UBSan, finite output, repeated animation deduplication, and a 0.75/1.0
transform record; it also compiles the actual production caller. No live-game
capture or visual correction is claimed.
