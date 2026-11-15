# Desktop input transport / integration handoff

Runtime worktree: `builds/ArTonelicoNative/private/runtime-desktop-v2`.

## Native pointer owner seam (no CMake source needed)

Include `host/desktop_pointer.hpp` (or add the runtime `host` include directory).
It contains a process-wide inline `desktop_input::pointer_bridge()` singleton.
This is transport only: **native widget hit testing/selection stays in
`native/at1_pointer.*`, not in the host**.

EE/native UI owner, each frame after positively identifying the active consumer:

```cpp
using namespace desktop_input;
pointer_bridge().publish(Surface{
    SurfaceKind::menu, generation, ps2::frames_run(), false, can_cancel
});
PointerCommand command;
while (pointer_bridge().take(ps2::frames_run(), generation, command)) {
    // command.action = activate or cancel
    // command.x, command.y = 0..65535 within the fitted game viewport.
    // Convert using the REAL consumer coordinate domain. Hit-test and
    // revalidate current native widget eligibility/selection here.
}
```

For a verified live dialogue:

```cpp
pointer_bridge().publish(Surface{
    SurfaceKind::dialogue, generation, ps2::frames_run(), can_advance, can_cancel
});
```

That enables one LMB Circle / RMB Cross pulse through the normal first pad;
there is no held-mouse auto-advance. Unknown/choice/crafting contexts MUST NOT be
published as dialogue. `generation` must change on consumer/screen identity
changes; publish `{}` when no supported UI is active. Context and queued commands
expire after two EE frames. Focus loss and host quick-menu ownership clear the
bridge. Dialogue pulses are checked against the current generation before use.
There are 16 bounded pending commands; overflow is refused. No guessed item
indices, native RAM reads/writes, or D-pad automation exist in this transport.

Only the game SDL window may submit input, only while focused; clicks in 4:3/16:9
letterbox bars are rejected using the existing `native_video::fit` contract in
SDL client units (DPI-independent ratios). Unknown native contexts preserve
explicit raw mouse bindings; an expired registered context fails closed instead
of falling back to Square/Triangle.

## Keyboard correction

The old `SDL_GetKeyboardState` final snapshot loses a DOWN/UP drained in one
poll, and subsequent fast window polls can overwrite a press before an EE frame
advances. `desktop_input::State` now records physical scancode transitions and
keeps the first published press through its EE frame; releases become visible
at the next frame. It clears on focus loss, ignores repeat resurrection, and
blocks menu-owned keys until release. The new semantic PC/gamepad profile and
source-bound native prompt slice are documented in
[`native-pc-input-prompts.md`](native-pc-input-prompts.md).

`keymap::defaults()` and `keymap::desktop_defaults()` retain the frozen raw and
previous desktop profiles for exact migration. The window's game-specific
`at1_host_input::defaults()` uses Enter / keypad Enter / Space / E for Circle
confirm, Esc / Backspace for Cross back, Tab / T for Triangle game menu,
P for Start, F3 for Select and Z for Square. F1 stays the useful host menu.
New keys.ini and explicit Restore Defaults use this profile. Only an exact
**complete stock input map** is upgraded in memory; custom maps and their file
bytes are retained. Raw Square/Triangle mouse defaults are absent: unknown
contexts are not a reason to synthesize game actions under the pointer.

## NO-GAME Windows regression runner

```sh
scripts/agent-storage run --task at1-input \
  --keep out/desktop-input-receipt.json --keep out/desktop-input-native.json -- \
  scripts/agent-python projects/ArTonelicoNative/tests/run_desktop_input.py \
  --runtime builds/ArTonelicoNative/private/runtime-desktop-v2
```

Uses existing SDL SDK/llvm-mingw, compiles the actual production headers and
keymap.cpp, syntax-checks host/window.cpp, creates a private non-input Win32
desktop and closes only its own worker. It never launches the game, switches
desktops, touches user data, or sends foreground user input. Windows WM key
messages are observed through the real SDL backend. Because SDL 2 Windows uses
`GetForegroundWindow` to assign keyboard window IDs, its private-desktop WM
stream cannot establish ordinary foreground focus: production-state tests use
normal `SDL_PushEvent` events bearing the owned window ID and synthetic focus
notifications. This is explicit in test case names; **actual foreground
keyboard/game scene acceptance remains the parent's test**, not `--press`.

## Optional closing native snapshot

Set `PS2_NATIVE_SNAPSHOT` to an absolute UTF-8 **new file** in an existing
parent directory. Closing the ordinary native SDL/WebGPU run keeps its normal
threading/pacing, posts the final diagnostic present, drains the VU/render
queues and calls synchronous `ps2::display_frame` on the SDL/render owner after
EE join and before teardown. `display_frame -> gs::display` is the public native
CPU/GPU readback path; `copy_frame` is async/previous-frame and is not used.
Single-threaded runs also capture before graphics shutdown.

**Parent integration gate for strict threaded tail capture:** the existing
`runtime/src/system.cpp::drain_vu_thread()` returns early for native GS when
`vu().empty()`. Its own source notes that an empty VU input ring can still have
an unpublished output batch. The external-GS branch already forces an
acknowledged fence. Extend that same fence requirement to
`PS2_NATIVE_SNAPSHOT` before accepting a strict final-frame capture; this lane
cannot edit system.cpp. The closing diagnostic present reduces ordinary tail
lag but is not a substitute for that acknowledged fence.

Output is binary P6 PPM in native display pixel dimensions, low-byte R / next G /
next B. It is NOT a desktop screenshot or a claim that the actual window was
visible. Files are created exclusively (`CREATE_NEW` on Windows), never
replaced; no parent directories are created. Invalid paths, bad/missing adapter
output, write/flush failures and external PCSX2 GS are explicit
`[native-snapshot] ERROR` messages and turn a successful exit into exit 1.
External GS never falls back to stale software/GPU pixels. Empty/unset env
keeps ordinary behavior unchanged.

The native NO-GAME harness covers UTF-8 paths with spaces/Cyrillic, exact P6
bytes/RGB order, overwrite refusal, external-GS refusal, relative/missing-parent
and invalid-UTF-8 errors, adapter failure and empty-success refusal. These are
writer/adapter-contract tests, not actual game GPU capture acceptance; the
parent's `probe_native --native-window --paced` owns that test.
