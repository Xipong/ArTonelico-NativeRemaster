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
