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

When all edits take effect on the next launch, the apply row reads **Save for
restart** («Сохранить для перезапуска»). One confirmation saves the edits; it
neither changes the running game nor starts a timer. The star still indicates a
value different from the current launch. With no new edits the row reads **No
changes to save**. If any edit changes the running game, the row instead offers
a 15-second preview; Keep saves the whole selection, and Cancel restores it. Recovery offers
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

### Windows acceptance: one confirmation, two launches

On the native Windows player, start at 2560×1440 widescreen and 75% render.
Open System → PC settings → Display, select 100%, and confirm **Save for restart**
just once. On the tested build the host accepted `command=6` with `preview=0`;
only `render_percent` changed in the isolated player INI. The menu displayed
«Сохранено. Нужен перезапуск.» and the current GS raster remained 1920×1344.
A fresh launch from that INI (no scale override) drew the same forest frame 8000
at 2560×1792. Both captures came from the 2560×1440 output; neither launch
wrote to the test save card. The live-window and mixed-edit rollback path is
covered separately in `tests/system_settings_host_cpu.cpp`.

## Editable text

Copy `localization/pc-settings.lang` to `user-data/pc-settings.lang`. If your
profile uses a different data directory, place it beside that profile's
`player-settings.ini`. Restart the game to load the file. The sample lists
stable keys for the PC settings add-on. Keep the version header and edit or
remove individual entries. A missing file uses the built-in text.

Save as UTF-8. Value rows use a colon followed by a space to position their
label and value. Keep that delimiter in edited value rows. A named field such
as `{width}` or `{seconds}` must appear exactly once, but fields can move
within a line. Keep `{pending}` in formats that include it. It provides the
restart marker when one is due. Write literal percent signs as `%` and literal
braces as `{{` or `}}`. The renderer supports printable ASCII and Russian
letters including Ё and ё.

The add-on falls back one line at a time when an entry is missing or invalid,
or the resulting text exceeds its glyph or width limit. Unknown keys are
ignored, and duplicate definitions use the built-in value for that key. Edits
use the bundled M PLUS Rounded 1c face. If it is unavailable, the add-on can
draw with its independent ASCII bitmap font. System control IDs, saved values
and restart behavior stay independent of the file.
