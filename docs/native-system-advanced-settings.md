# Advanced settings inside the original System page

Original System → PC settings → More settings now opens another view of the
same source-bound seven-row page. It provides Cursor, internal Scale, presentation
Mode, frame Queue, Basic settings, Apply/Keep and Back/Cancel. The basic view keeps
resolution, fullscreen and FPS. No new guest widget count, row geometry, stack
reservation or AOT instrumentation is introduced.

Mode and Queue rows are explicitly marked **restart**. They edit the canonical
requested `present_mode` and `frame_latency` settings and save through the existing
preview/Keep transaction. They do not reconfigure the live GPU swap chain.
Modes are Auto/FIFO/Mailbox/Immediate/Relaxed; queue choices are Auto or 1–8.
Actual surface support/fallback and queue behavior remain the backend's existing
policy. No input-latency, VRR or interpolation improvement is claimed.

The host initializes these requested values from the launcher handoff. Older
callers whose video snapshots do not contain these fields preserve the existing
advanced keys rather than resetting them. Cursor/FPS/window preview behavior is
unchanged. Scale/presentation settings apply on a subsequent cold start.

More/Basic are confirm-or-click navigation, not mouse-wheel adjustments. Changing
views resets selection and invalidates the previous pointer surface and keyboard
navigation owner. A queued click from the former view cannot be interpreted as a
different command on the new view. During preview, edits/page changes are refused
until Keep or Cancel; failed requests preserve the current transaction.

Checks: real source-bound AOT System lifecycle and original arrow handlers;
production PC draw → submission → native presentation acknowledgement → advanced
row command and stale-view refusal under ASan/UBSan; real host routing fragment
through preview/Keep/save/cancel under UBSan. No full build, live Windows visual
acceptance or whole-game acceptance is claimed.
