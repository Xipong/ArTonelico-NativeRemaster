# Native host input protocol boundary

`upstream/runtime/host/native_input_protocol.hpp` owns the existing value contract:
SurfaceKind, PointerAction, DragRegion, Surface, PointerCommand, PointerResult,
and HostEnvironment. It depends only on standard array and integer definitions.
There is no SDL, guest address, render backend, queue, callback or ownership policy.

The existing namespace, enum underlying types/ordinals, aggregate field order,
defaults, layouts and equality definition are unchanged. `desktop_pointer.hpp`
includes this header and retains all locking, lease, queue, gesture, freshness and
native-input arbitration behavior. Existing includes remain source compatible.
No new actions, input permissions or screens are admitted.

The header is an adjacent host source dependency, not a canonical native adapter
receipt module. It is included by the runtime source tree collector and does not
belong in input_source_profiles.py's adapter receipts/staged runtime-include map.
Tests compile the two host headers from an isolated staged directory, compare all
value-type size/alignment/field offsets and enum properties to frozen original
definitions, and execute the real SOURCE collector/filter/hash path. Source
closure is not a claim of new PLAYER transitive-tool attestation.

ABI parity is tested against the original definitions using the running compiler;
this is not an assertion that different platform ABIs have identical padding.

The two existing explicit test receipts (`run_desktop_input.py` and
`test_ee_hotload.py`) include this dependency's bytes when the selected transport
contains the actual protocol include. Historical self-contained runtime headers
remain testable without requiring a file they never used. Their compilation and
execution commands are unchanged; Windows/EE execution is not claimed by the
receipt regression. The actual Windows and EE consumer functions run their
source enumeration, hashes and receipt writing against temporary source trees,
with compiler/executable calls explicitly mocked. New and historical transports
are covered, and missing required headers fail before those calls. This is
metadata-flow evidence, not Windows or EE execution.
