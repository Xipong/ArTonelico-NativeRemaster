# Public PC controls entry

The public native PC root now contains Continue, Settings, Controls, and Exit.
Controls opens the existing keyboard/mouse binding editor, not the developer
menu and not a second binding implementation. The same capture, reserved-key
validation, conflict handling, persistence, and confirmed defaults restoration
remain owned by the host input/keymap path.

Back returns to the originating public or developer menu and restores its
Controls selection. Leaving/reopening the menu clears capture and confirmation
state. Settings and the original game's System/Audio pages are unchanged.

`tests/test_public_controls.py` exercises the actual rendered mouse hit region,
capture ownership, defaults confirmation, Back, reopen, public Settings/Exit,
and the existing developer-menu path under ASan/UBSan. It is not a Windows
gameplay or hardware-input acceptance test; no full build was performed.

## Public action scope

The public editor exposes the 24 physical actions from `DpadUp` through
`Select`: four directions for each stick/D-pad and the actual controller
buttons. Upstream `Roll` (stick mirroring) and `Rage` (L3+R3 macro) are not
Ar tonelico actions and are no longer advertised here. They remain supported
in existing custom `keys.ini` files and the developer editor.

Public Restore defaults updates only those 24 displayed bindings. Existing
macro, Help, and Menu bindings are preserved, including their file lines.
The developer editor retains its prior 26-binding restore behavior. Ordinary
binding assignment keeps the existing conflict/swap semantics; this change
does not delete or reinterpret custom mappings at startup.
