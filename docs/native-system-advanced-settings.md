# Advanced settings inside the original System page

Open **Options/System → PC settings** from title Options or the in-game System
menu. The basic view includes Resolution (window client size), Fullscreen
(borderless desktop), Present cap, Display settings and Audio settings.
**Display settings** holds Aspect, Render, and links to Advanced display and Audio.
Advanced display holds Cursor, presentation Mode, and frame Queue. The views reuse
the source-bound seven-row page and its existing guest widget/stack allocation.

- **Aspect**: `4:3 (classic)` or `16:9 (partial)`. The latter cold-starts the
  existing source-bound wider projection and composition hooks. Unconverted
  scenes can stay 4:3; this is not a full-game widescreen conversion or a stretch.
- **Render**: 50/75% lower targets (upscale), 100% fitted output target (default),
  125/150/200% supersampling targets. The percentage is relative to each axis
  of the fitted drawable at startup; the GS grid is discrete and may be capped
  by the GPU. Legacy `Nx` is shown separately and never equated with `N×100%`.
- `*` marks a choice differing from launch. Resolution/fullscreen preview changes
  the actual SDL window live, but the sample grid and Aspect stay at launch values.
  The percentage grid is sized again on cold launch after a kept window change.
- Use arrows/D-pad (up/down selects, left/right adjusts), the configured Confirm
  button on links or Preview/Keep, and Cancel to back out. Click adjusts/opens a
  presented row; hover/wheel can adjust values on the native page, right click
  cancels. F1 / Guide / Select+Start opens the debug overlay's Settings instead.
- **Preview** starts a 15-second review. **Keep** commits to `player-settings.ini`;
  Cancel, focus loss or timeout restores the previous live choices and does not
  persist. After a kept restart-only change, exit and launch again normally.
  Changing unrelated rows does not replace a saved legacy `scale`. Explicitly
  selecting and keeping a percentage replaces `scale` with `render_percent`.

Mode and Queue rows are explicitly marked **restart**. They edit the canonical
requested `present_mode` and `frame_latency` settings and save through the existing
preview/Keep transaction. They do not reconfigure the live GPU swap chain.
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
