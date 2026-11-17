# Native input lifetime

`at1_input_lifecycle.hpp` owns controller timing and suspension without SDL,
guest RAM, or renderer state. `host/window.cpp` supplies the actual controller
values, focus/menu permission and clock, then publishes only admitted output.

The Select delay still reserves Select+Start for the PC menu. `PortGate` now
also observes the physical Select value when waiting for release, so its
300 ms delay cannot accidentally make a held controller look neutral. Opening
or closing a host menu and losing focus discard delayed taps. Detaching a pad
discards its Select state while retaining any active port suspension.

Pointer transport separately invalidates its presentation when focus, renderer,
viewport or aspect changes. Returning to the old host context does not restore
the old surface: its native owner must publish a surface again. Stale owned
clicks remain consumed, avoiding a fallthrough into raw mouse bindings.

The CPU regressions cover these transitions without game data. SDL fixtures
use a real isolated dummy window; a full Windows gameplay check is separate.
