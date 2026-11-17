# Dormant source-bound HSE owner hooks

The resource instrumentation pipeline now emits separate HSE ownership hooks, rather than reusing the world-scene capture path. Complete original AOT and ELF spans are checked before transformation. Existing statements and cycle accounting remain intact, and composed inverse transforms recover the original source. Build and package inventories carry both headers and the new instrumenter with canonical hashes.

The adapter is **disabled by default**, has no environment-variable enable switch and is not armed by host startup. Disabled calls return without reading guest memory. The explicit single-EE-producer configuration API exists for the private acceptance fixture and future integration; it must not be called concurrently with EE execution. It accepts only the pinned code image and uses bounded live code checks to invalidate on source drift. This live checksum is a drift detector, not cryptographic authentication; the build gate binds complete SHA-256 spans.

## Lifetime and draw admission

- Entry to actual `0x125C00` invalidates the prior HSE ticket before guest writes. Only its matching successful return, address, stack and return address can seal a fresh epoch.
- The fixed 64-slot ledger does not evict unrelated owners. Capacity exhaustion refuses new owners. Counters do not reset across configuration changes, and serial exhaustion fails closed.
- Entry to `0x1DB6E8` clears the previous draw scope. Admission at `0x1DB7A4` happens only after the original flag/alpha/alternate-renderer branches. It requires a known reset ticket, matching owner/stack and bounded object/resource/optional-vector inputs.
- Return from the actual HSE draw at `0x1DB7F0` can seal a value-owned receipt only while those inputs and the epoch remain unchanged. Other exits abort the scope. A receipt is consumed once; reset, source drift and reconfiguration invalidate retained state.

Receipts contain original object/HSE addresses as provenance, an epoch, copied position/vector inputs and a resource-address value, cel/timer/alpha/style and final XY/Z. The observed draw sequence is **not** a source simulation tick. The optional vector pointer is **not** a camera identity. No receipt permits rendering by itself: resource lifetime, all reset/destruction paths, source frame completion, scene order, background/occlusion and synchronized queue transport still require proof. No live interpolation or frame replacement is enabled.

## Acceptance

`test_native_hse_owner_hooks.py` inserts the actual authored hooks into the pinned original reset/wrapper functions and executes the real B01 lifecycle twice, disabled and explicitly enabled. Full GIF bytes remain equal to the independent original oracle. Successful receipts carry the actual owner epoch and coordinates; repeated receipt consumption fails. Interrupted/mismatched reset and live-code drift refuse ownership. The fixture never writes user saves and keeps all game inputs and generated source private.

`test_hse_owner_epoch.py` exercises bounded capacity, repeated and stale completion, same-address reuse, retirement and reconfiguration. `test_hse_owner_instrumentation.py` checks source/ELF bindings, drift/duplicate refusal, inverse fidelity and composition with the existing world-sprite instrumentation. These are targeted tests, not a full build or live-game acceptance.
