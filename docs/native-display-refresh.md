# Display-aware presentation choices

The FPS row in the native PC settings now adds the current window display's
reported refresh rate to its normal choices. This covers displays such as75,
100,170,180,360Hz without assuming that every monitor uses144 or240Hz.

The host queries SDL's current display mode each time the FPS row is edited, so
moving the window to another monitor or changing the desktop mode is not cached.
Choices are sorted and deduplicated; unlimited remains last. An already selected
custom cap remains selectable after a monitor move. Detection failure or unknown
refresh falls back to the ordinary choices plus that current cap.

Detection never applies a setting by itself. The user still edits a draft and
uses the existing Apply/Keep/Cancel transaction. Persistence remains a numeric
`fps_limit`; no config migration or change of the default60 cap. SDL2 reports
integer Hz here, so this does not claim fractional59.94/119.88Hz precision.

This changes native presentation frequency only. It neither advances EE/audio
clocks nor generates new animation poses. High-refresh rendering of original
animation still requires the separate interpolation work.
