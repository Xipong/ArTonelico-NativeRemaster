# Native PC settings view model

`at1_pc_settings_model.hpp` owns the presentation model for the existing seven-row
PC settings page. It includes no CPU, RAM, renderer, SDL or transaction APIs.
`at1::pc_settings::build(view, selected, waiting)` returns owned display strings
and a status note. `russian_line` translates the authenticated ASCII page protocol
to Unicode text for the existing native glyph renderer.

`View` aliases the unchanged `ps2::at1_system_menu::HostView` transport. Its type
name, field order and defaults are retained. The runtime adapter still owns source
admission, selection and input, guest text encoding, draw authentication and
presentation acknowledgement. `decorate_page` and `pc_line` consume this model;
there is no second settings transaction or inert UI toggle.

The original 30-glyph source line and seven selectable rows remain the limits.
Unknown host diagnostics remain visible, and a pending request takes precedence
over a status note. The native font path and original fullwidth font fallback are
unchanged. `tests/test_native_pc_settings_model.py` checks the independent model
and the real decorator with controlled RAM; no full game/GPU acceptance is claimed.
