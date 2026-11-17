# Display-aware window sizes

The PC settings Resolution row includes the desktop mode dimensions reported
for the monitor containing the game window. It also retains the current custom
window size when that is not a preset. Choices are ordered by pixel area and
deduplicated. The monitor is queried on each edit, not cached at startup.

Examples include 1920x1200, 2560x1600, 3440x1440 or 5120x1440 when reported by the
current display. Unknown or implausible SDL mode dimensions add no new choice;
existing presets and the current custom size remain. Merely moving monitors or
querying the list never changes the saved window size.

These are host window dimensions, **not a new projection mode**. Existing
aspect-fit/widescreen behavior, PS2 internal scale, scene geometry and field of
view are unchanged. A 3440x1440 window does not mean newly rendered 21:9 scenery.
Borderless fullscreen continues to use the existing desktop-fullscreen path.
SDL desktop-mode dimensions and OS window-coordinate units may differ under
high-DPI scaling; the existing setter checks the actual accepted window size
and rejects/rolls back unsupported requests rather than silently saving them.

Apply starts the existing preview. Keep saves through the canonical settings
backend; Cancel, focus loss or the preview timeout restores the previous choice.
This change does not touch simulation speed or the presentation limit.
