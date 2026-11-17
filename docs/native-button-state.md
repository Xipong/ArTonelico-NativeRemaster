# Native button lifecycle component

`native_button_state.hpp` isolates the existing per-button polling/frame ledger
from SDL event routing. It owns only held, pulse, presented, blocked, frame and
opaque generation values. It has no SDL, guest-memory, game-button, action,
viewport, dialogue, or global-state dependency.

The host retains device/window ownership, focus, input index checks, semantic
arbitration and dialogue-generation validation. In particular, dialogue validity
is checked before the existing slot is sampled, and invalid pulses are reset
without publication. Focus reset and suppression still run at their original
host call sites. No extra inputs or changes to keyboard/controller policy are
introduced.

The differential fixture retains the original state transitions verbatim and
enumerates every sequence of up to six operations from ten operations: reset,
allowed and blocked press, release, suppression, two generation taps, and three
sample frame values. This covers 1,111,111 prefix states, with additional repeated,
backward and wraparound frame sampling probes on copies at each prefix. This is
bounded exhaustive transition comparison, not a proof of every unbounded input
history. The header also compiles in isolation using only standard types.

The actual Win32 receipt function binds the adjacent header only for selected
host sources that include it. Metadata tests preserve coordinate/protocol header
hashes and cover historical source, current source, and missing dependency. Only
compiler/executable boundaries are mocked; these tests do not execute Windows.
The actual SDL dummy-window oracle also compiles the frozen previous complete
host State alongside the new State and compares 100,000 samples after 50,000
identical key, wheel, focus, suppression and frame events. Separate dialogue
confirm/cancel cases cover generation drift, permission loss, changed surface
kind and expired frames. This exercises the unchanged host guards, not a new
semantic policy. The existing pointer-drag fixture and original host keyboard
and lifecycle fixture sources are additional ASan/UBSan regressions. No game or
render output is validated by these fixtures.
