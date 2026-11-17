# Native actions and source pad projection

`native_action_state.hpp` owns the existing physical input Snapshot alias and
binding query, plus a resolved ActionSnapshot of keymap action bits and native
pointer confirm/cancel intents. It uses only standard types and the unchanged
keymap declarations. It knows neither SDL event ownership nor source pad masks.

`source_pad_projection.hpp` is the explicit backend adapter for the existing
16-bit source controller encoding. The original `buttons(config, state)` entry
point remains an inline compatibility wrapper. Existing masks, action ordering,
Rage combination and pointer intent overlays are preserved. Roll, stick-direction,
Help and Menu actions are not newly projected into source button bits. Platform
bindings, parsing, action ordinals and controller input handling are untouched.

The original physical Snapshot type, 1024-bit extent, input constants and query
signature stay identical. ActionSnapshot is a new host-local value, not a wire
format or replacement controller ABI. Resolving assumes the same SDL-owner
thread and stable configuration as the existing caller; concurrent unsynchronized
configuration mutation is not supported or newly introduced.

The frozen original binding query and complete pad projection serve as the
oracle. Tests compare all single input/action bindings including invalid and
duplicate IDs, all 65,536 source button patterns with eight independent
Rage/pointer overlays, and 20,000 deterministic randomized configurations. The
resulting 572,960 comparisons cover both native resolution and the old public
projection entry point. This is not an exhaustive proof of all configurations.

This decomposition adds no game feature and does not change keyboard mappings.

The Win32 input metadata consumer conditionally binds both adjacent headers for
selected current host sources. Its real receipt-writing path is tested against
the frozen pre-extraction host and current host, preserving protocol, coordinate
and button lifecycle dependencies. Removing either new header fails before the
mocked compiler boundary. This is metadata validation, not Windows execution.
Tracked host headers are already included by source-tree packaging; no canonical
source adapter inventory is enlarged for this host-only decomposition.

An additional SDL dummy-window oracle compiles the complete published previous
host State and projection in a separate namespace alongside the current host.
It compares 100,000 native action and projected button samples under identical
key, wheel, focus, suppression and frame events, plus dialogue intent revocation
cases. Both hosts use the current PointerBridge environment-admission policy.
The existing SDL drag and current host keyboard/lifecycle tests also run against
this decomposition. These tests do not launch the game or establish GPU, Windows
or controller hardware acceptance.

Against the current build/export tools, an additional delivery test creates
only a disposable invented Git source subtree and executes the actual complete
source binding capture/validation and `add_source_tree` collector. Both new host
headers appear with their content hashes in the producer inventory and source
payload; current and historical host trees are accepted, while changed or
missing bound headers are refused. No Git, hashing or collector boundary is
mocked in this test. It does not exercise an entire release ZIP or PLAYER binary
attestation, and makes no changes to their schemas or canonical shared headers.
