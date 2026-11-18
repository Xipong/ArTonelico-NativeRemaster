# Native PC settings view model

`at1_pc_settings_model.hpp` owns the presentation model for the existing seven-row
PC settings page. It includes no CPU, RAM, renderer, SDL or transaction APIs.
`at1::pc_settings::build(view, selected, waiting)` returns owned display strings
and a status note. `russian_line` translates the authenticated ASCII page protocol
to Unicode text for the existing native glyph renderer.

`View` aliases the `ps2::at1_system_menu::HostView` transport. Its live `widescreen`
field controls geometry, separate from the planned aspect and render values.
The runtime adapter still owns source
admission, selection and input, guest text encoding, draw authentication and
presentation acknowledgement. `decorate_page` and `pc_line` consume this model;
there is no second settings transaction or inert UI toggle.

The original 30-glyph source line and seven selectable rows remain the limits.
Unknown host diagnostics remain visible, and a pending request takes precedence
over a status note. The native font path and original fullwidth font fallback are
unchanged. `tests/test_native_pc_settings_model.py` checks the independent model
and the real decorator with controlled RAM; no full game/GPU acceptance is claimed.

## Context and actions

The presentation cap displays `Unlimited` for zero and includes `FPS` for a
positive cap. Its selected-row help states that game speed remains unchanged.
Cursor size distinguishes the automatic window/DPI policy from an explicit
percentage. The Display view distinguishes classic 4:3, partial 16:9, fitted
output targets, upscale/supersample targets and the legacy multiplier. A star
marks launch-relative changes; presentation mode and queue depth
retain their restart labels, and a nonzero queue shows its unit in frames. These
are requested settings: the GPU's existing supported-mode fallback still applies.

The apply row first offers a 15-second preview, then offers to keep/save the
changes. Cancel during preview restores the previous settings. Recovery offers
retrying restoration, including the requirement to restore successfully before
returning. Help describes those existing host transactions; the model never
executes them. Waiting status, explicit host errors, save results and the live
countdown all take precedence over contextual help.

All authored help is checked at compile time against the existing 30-glyph limit
in both ASCII and Russian. CPU tests check every displayed mode, queue value,
cursor preset, render scale and action state in the pure model. The real decorator
and caption consumer are exercised with basic, advanced, audio, preview, recovery
and diagnostic snapshots. Long external diagnostics keep the adapter's existing
clipping rule; the pure model exposes the bounded complete host note to other UIs.
