# PC page: host integration seam

The checked UI stage now injects a real seventh System row and a child of that
System owner. It is **gated off until the host publishes `available=true`**.
Canonical API: `native/at1_system_menu.hpp` (mirrored into runtime).
The mailbox itself needs no new compilation unit or SDK. The subsequent direct
native renderer adds two bound headers/inventory mappings; see
[native draw handoff](native-ui-render-slice.md). The UI output
receipt adds `system_page`; its profile SHA changes and old UI receipts must be
regenerated. Parent owns any exact-key build/export receipt validator updates.

## Implemented UI-thread integration

`host/window.cpp::service_system_settings` owns this protocol.
`edit_player_setting` is shared with the debug menu; neither path duplicates
the persistence/preview implementation. All host quickload inputs cancel the
preview and invalidate page request generations first.

Include `at1_system_menu.hpp`, alias `ps2::at1_system_menu`. During each ordinary
host input pump (not inside quickmenu and without pausing EE for this page):

1. Publish `HostView` from the existing `g_settings.draft` and preview state.
   Set `available=true` only when System may use the existing settings owner.
   This publication does not open quickmenu, draw an overlay, or change settings.
2. Drain `host_take(HostRequest&)` once. Execute the matching operation using the
   existing host transaction and shared value cycles, **not a new settings copy**:
   - `begin`: refresh live window fields as the existing settings entry does,
     then `g_settings.edit()`.
   - `resolution/fullscreen/fps/cursor/scale`: existing settings command editing
     behavior, with signed `step`. Refuse edits while preview is active.
   - `apply`: existing `Session::apply(now, set_player_video)`; when preview is
     already active this keeps/persists it through the existing backend.
   - `cancel`: existing `Session::cancel(set_player_video)`; accepted only after
     rollback succeeds. This returns to System, not out of the whole menu.
3. `host_complete(request, new_view, accepted)` after the operation completes.
   Rejected cancel stays on the child, so a rollback failure is not hidden.
   Duplicate/stale/foreign replies are rejected. Requests are one-at-a-time.
4. Keep running the existing preview timeout/focus-loss `Session::tick`. Publish
   its new view. Never process SDL or write INI on the EE worker.
5. Before cold boot, quickload or another host reset, cancel the preview with the
   existing setter, then `host_reset()`, then publish the new host snapshot.
   This invalidates pending replies; restored guest pages return to their parent
   rather than replaying pre-reset commands. Do not withdraw availability while
   leaving a preview live. Availability is not a replacement for rollback.

The mailbox carries printable ASCII labels/status; the compatibility page lowers
them to verified **fullwidth/CP932 glyph pairs** in the original game font in both
JP and RU sessions. That fallback does not claim new Russian text bindings.
The admitted direct native child consumer derives Russian PC labels from these
same owned strings using its bundled immutable native atlas; it never puts UTF-8
into the original guest parser. Non-ASCII status
bytes become a supported question-mark glyph, not falsely decoded UTF-8.
`HostView.note` is 96 bytes including NUL; the native display keeps at most
30 glyphs, so keep messages short. Rows are resolution, fullscreen,
presentation FPS (not simulation speed), cursor, internal scale (restart),
apply/keep, back/cancel. The original selector supplies navigation/confirm/cancel.
Root's original six handlers remain intact.

## Ownership and fallback

The original 1600-byte System owner and all original functions stay present.
An admitted wrapper adds 6144 bytes of its own stack for private widget lists,
NUL-terminated strings and page state; exit releases that extension only after
the original epilogue has restored its frame/registers. It never extends or
modifies the global template. Original preparation still handles six-row root
values, including low-budget preemption. The child has an explicit handled
branch to the real draw continuation, and handled updates branch to the real
update epilogue. Setting `c.pc` without a generated branch is never used as a
control transfer. The checked ELF/full AOT bodies cover the wrapper, consumers,
selector and text widget constructor/case.

## Acceptance boundary

`test_native_system_page.py` runs actual translated System lifecycle, selector,
widget traversal and text-widget constructor, with controlled scheduler,
decorative animation and GS/font leaves. It exercises the real host `Session`
with an owned settings file and a modeled live window setter. This is **not**
linked host-window integration or GPU/text visual acceptance. The parent must
run the full build and original-System JP/RU visual/input checks before treating
this as an enabled shipping entry. Existing original-System baseline evidence
must not be renamed as new-page evidence.
