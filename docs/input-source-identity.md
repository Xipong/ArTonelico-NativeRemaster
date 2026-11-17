# Standalone input snapshot source identity

Current UI, name and caption snapshots include a mandatory source-identity
contract and exact bounded local helper digest map. Applying an older snapshot
requires regenerating it with the current producer. Previously archived producer
implementations retain their original contracts; output receipt format strings,
PLAYER schemas, emitted AOT and runtime behavior are not migrated.

The map covers the reviewed local helper roster, including its implementation.
It detects source changes between snapshot and apply. It is not a signature,
filesystem atomic snapshot, authorization token, or proof of game validity.
The separate PLAYER source maps are self-consistency records, not authenticated
artifact signatures; coordinated metadata rewriting is outside that guarantee.

Author validation: 18 focused tests passed, including fresh-process actual
UI/name/caption apply with byte-identical generated C++ compared with the prior
producer; changed helpers, omitted/wrong map entries and stale snapshots refuse
before output publication. Actual SOURCE export rejects omitted or rehashed
identity helper, relocated snapshot APIs work, and legacy standalone SOURCE and
recorded PLAYER inventories retain their previous acceptance. This is not a
whole-game build or a Windows/GPU execution check.
