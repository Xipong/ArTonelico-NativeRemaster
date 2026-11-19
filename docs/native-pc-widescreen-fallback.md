# PC child page: widescreen alignment guard

> Historical source-page fallback. Modern PC children now use their own
> full-window canvas and exact presentation receipts; they do not depend on
> this old source-text affine guard. See
> [native-ui-coordinates.md](native-ui-coordinates.md) and
> [native-widescreen.md](native-widescreen.md) for the current paths.

The original text packet consumer applies the certified widescreen composition
`x' = 80 + 0.75*x` inside the unchanged 640-wide game domain. The native PC glyph
atlas currently bypasses that consumer and publishes an untransformed 432x268
canvas. For example, a glyph origin at x=191 should become x=223.25. Merely
shifting the canvas origin does not fix the different horizontal scale, and
rounding each glyph width separately introduces another accumulated mismatch.

Until the atlas supports the same source-owned affine transform, the host now
publishes the selected widescreen mode in `HostView`. **Only the authenticated
PC settings child** refuses its native replacement in that mode. It returns to
the existing original list/font-packet consumer before asking for a flush or
submitting a canvas. A refusal after an existing flush restores its original
continuation argument, as other native-page refusals already do.

Scope: no global coordinate offset, no viewport change, no change to 3D,
dialogue, battle captions, input prompts, controller/mouse routing or other
native UI. The 4:3 native page, settings transactions and authored widget data
are unchanged. The widescreen fallback temporarily uses the original page
text rather than the richer native PC font; it does not claim full native
widescreen support.

`native_pc_density_cpu.cpp` exercises the production page hook with a controlled
authenticated owner. It checks pre-flush refusal without CPU/widget writes,
post-flush argument restoration and zero native submissions in widescreen,
then verifies that returning to 4:3 still uses the existing atlas path.
The fixture is not live gameplay. Full native widescreen support requires a
coherent affine atlas/GPU sampling implementation, not removal of this guard.
