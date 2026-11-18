# Advanced settings inside the original System page

Open **Options → PC Settings** from the title screen or **System → PC Settings**
while playing. Choose **Resolution** for the window size. The basic page also
holds Fullscreen, Present cap, Game & display settings, and Audio settings.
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
  125/150/200% supersampling targets. The percentage is relative to each axis
  of the fitted drawable at startup; the GS grid is discrete and may be capped
  by the GPU. Legacy `Nx` is shown separately and never equated with `N×100%`.
- `*` marks a choice differing from launch, even after it is saved. It is not an
  unsaved-edit marker. Resolution/fullscreen preview changes
  the actual SDL window live, but the sample grid and Aspect stay at launch values.
  The percentage grid is sized again on cold launch after a kept window change.
- Use arrows/D-pad (up/down selects, left/right adjusts), the configured Confirm
  button on links or the action row, and Cancel to back out. Click adjusts/opens a
  presented row; hover/wheel can adjust values on the native page, right click
  cancels. F1 / Guide / Select+Start opens the debug overlay's Settings instead.
- **Save for restart** appears when every edit is to a next-launch setting:
  Aspect, Render, Language, Wall textures, Soundtrack, presentation Mode, frame
  Queue, audio Buffer or audio Output.
  One confirmation saves those edits to `player-settings.ini` without changing
  the running game. Exit and launch again to apply them. If there are no edits
  to save, confirming again does not start a preview or write the file again.
- When any edit affects the running game, **Preview** starts a 15-second review.
  **Keep** commits to `player-settings.ini`;
  Cancel, focus loss or timeout restores the previous live choices and does not
  persist. For mixed edits, any kept next-launch setting still takes effect
  only at the next launch.
  Changing unrelated rows does not replace a saved legacy `scale`. Explicitly
  selecting and saving a percentage replaces `scale` with `render_percent`.

Mode and Queue rows are explicitly marked **restart**. They edit the canonical
requested `present_mode` and `frame_latency` settings without reconfiguring the
live GPU swap chain. Audio Buffer and Output do not reopen the active device.
Modes are Auto/FIFO/Mailbox/Immediate/Relaxed; queue choices are Auto or 1–8.
Actual surface support/fallback and queue behavior remain the backend's existing
policy. No input-latency, VRR or interpolation improvement is claimed.

The host initializes these requested values from the launcher handoff. Older
callers whose video snapshots do not contain these fields preserve the existing
advanced keys rather than resetting them. Cursor/FPS/window preview behavior is
unchanged. Aspect, render target and presentation mode/queue apply on a subsequent cold start.

Page links are confirm-or-click navigation, not mouse-wheel adjustments. Changing
views resets selection and invalidates the previous pointer surface and keyboard
navigation owner. A queued click from the former view cannot be interpreted as a
different command on the new view. During preview, edits/page changes are refused
until Keep or Cancel; failed requests preserve the current transaction.

Checks: real source-bound AOT System lifecycle and original arrow handlers;
production PC draw → submission → native presentation acknowledgement → advanced
row command and stale-view refusal under ASan/UBSan; real host routing fragment
through preview/Keep/save/cancel under UBSan. No full build, live Windows visual
acceptance or whole-game acceptance is claimed.
