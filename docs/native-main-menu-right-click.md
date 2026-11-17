# Main-menu right-click cancellation

Right click requests the original Cancel action for a source-owned main game menu (native builder modes 0, 1, 2). It is not a global Escape/Cross mapping and does not close arbitrary overlays.

Admission requires the original builder/lifetime, completed menu draw and successful presentation ACK, matching actual viewport, and a fresh (at most two frames) immutable snapshot. The original selector flag `0x400` must permit cancellation. Layout, item identities/flags, selected row, mode and generation are checked again at consumption. Existing 4:3 and wide menu presentation admission is retained; this does not open Shop wide mouse support.

The host command is staged at the original confirm-read seam and consumed once at the distinct original cancel-read seam (`11e900`). Native keyboard/gamepad input wins before read-kind arbitration, including a disabled native confirmation that returns early. No focus address or global pad word is written for cancellation. The shared selector must belong to `menu+28`, with return `2bec6c`, original stack ownership and saved caller `2bf5b0`.

Original selector result 2 reaches `2bf608 -> 2bf6ac`, which performs the original cleanup calls and unwinds the original 44848-byte menu frame. The CPU fixture executes this branch; the three cleanup callees remain explicitly observed external boundaries. This is not a live renderer, audio/resource deallocation, or playthrough acceptance claim. No game assets, generated retail code or player saves are included.

Regression runs use the existing `tests/test_desktop_pointer_coordinator.py` and `tests/test_native_crafting_pointer.py` private-source fixtures. They require the pinned retail ELF/AOT under `AT1_PRIVATE_ROOT`; the standalone bridge fixture also requires `AGENT_OUT_DIR` for temporary output. CPU sanitizer runs can use a compiler wrapper enabling AddressSanitizer/UndefinedBehaviorSanitizer. LeakSanitizer is disabled under ptrace in the test environment.
