# Advanced settings inside the original System page

Open **Options → PC Settings** from the title screen or **System → PC Settings**
while playing. Choose **Resolution** for the window size. The basic page also
holds Fullscreen, Present cap, Game & display settings, and Audio settings.
The PC submenu retains the original System artwork, selection plates and arrows.
Help and transaction status share a separate, non-interactive well below the
seven choices. It uses the original Sound panel's fill, frame atlas,
horizontal position, width and left caption inset. The frame keeps its
original eight-pixel top and bottom bands and resizes the middle, without
speaker art or the option bezel. Five source pixels separate the well from
the last option's full bezel. The two-line well uses the same source anchor
in both aspects and follows the existing scene projection. There is no host
overlay.
The typed glyph renderer measures and wraps the selected caption using the
same face, logical size and fade as the other PC text. The original type-15
fallback uses two bounded CP932 lines. Help does not add a selector row or
mouse target, and it does not change the settings transaction.
Rows keep the original shallow staircase in both 4:3 and 16:9. Each row's text,
selection highlight, arrow positions and pointer bounds follow that row.
On the native wide route, the original plates and the glyph canvas are
projected together once. On the original 4:3 route, the same source rows and
pointer bounds are resolved against the fitted 4:3 picture.
**Game & display settings** holds Aspect, Render, Advanced display, and Language.
**Advanced display** holds cursor size, presentation mode, frame queue, and the
wall texture choice when the reviewed Q38 pack is installed. The views reuse
the source-bound seven-row page and its existing guest widget/stack allocation.
**Audio settings** also shows **Soundtrack** when a compatible pack is installed
in `music-pack/` beside `ArTonelico.exe`.
Choose **Installed** to enable it or **Original** for the original music.

- **Aspect**: `4:3 (classic)` or `16:9 (partial)`. The latter cold-starts the
  existing source-bound wider projection and composition hooks. Unconverted
  scenes can stay 4:3; this is not a full-game widescreen conversion or a stretch.
- **Render**: 50/75% lower targets (upscale), 100% fitted output target (default),
  125/150/200% supersampling targets. Preview changes the native scene's raster
  against the current fitted drawable in physical pixels. Window resizing and
  fullscreen also change that fitted area. The compatibility GS grid is fixed
  for the session and is not the native scene texture.
- `*` marks a restart-only choice differing from launch, even after it is saved.
  It is not an unsaved-edit marker.
- Use arrows/D-pad (up/down selects, left/right adjusts), the configured Confirm
  button on links or the action row, and Cancel to back out. Click adjusts/opens a
  presented row; hover/wheel can adjust values on the native page, right click
  cancels. F1 / Guide / Select+Start opens the debug overlay's Settings instead.
- **Save for restart** appears when every edit is to a next-launch setting:
  Aspect, Language, Wall textures, Soundtrack, content packs, audio Buffer or
  audio Output.
  One confirmation saves those edits to `player-settings.ini` without changing
  the running game. Exit and launch again to apply them. If there are no edits
  to save, confirming again does not start a preview or write the file again.
- When any edit affects the running game, **Preview** starts a 15-second review.
  **Keep** commits to `player-settings.ini`;
  Cancel, focus loss or timeout restores the previous live choices and does not
  persist. For mixed edits, any kept next-launch setting still takes effect
  only at the next launch.
  A failed live transition or a failed Keep cannot save the candidate. If
  restoration fails, retry it before returning to the game or loading a state.
  Only edited keys are saved; a resolution edit writes both client dimensions
  with `profile=custom`.

**Mode** and **Queue** preview requested `present_mode` and `frame_latency` on
the active swap chain. Modes are Auto/FIFO/Mailbox/Immediate/Relaxed; queue
choices are Auto or 1–8. These are backend requests, not guarantees of support,
VRR, or input-latency improvements. Audio Buffer and Output still do not reopen
the active device.

Page links are confirm-or-click navigation, not mouse-wheel adjustments. Changing
views resets selection and invalidates the previous pointer surface and keyboard
navigation owner. A queued click from the former view cannot be interpreted as a
different command on the new view. During preview, edits/page changes are refused
until Keep or Cancel; failed requests preserve the current transaction.

CPU checks exercise the original page's real host routing and the production
setter with controlled SDL/GPU boundaries, including focus loss, timeout,
failed restoration and concurrent INI writes. They are not Windows/GPU visual
acceptance.
