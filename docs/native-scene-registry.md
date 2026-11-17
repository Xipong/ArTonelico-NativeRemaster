# Native live scene actor queries

Two real scene-object registry consumers now use a bounded native query:
`0x1af104` searches signed actor ID at object+8; `0x1af14c` searches the original
signed secondary key at object+186. Both search the same thirty-slot live table
at `0xd11e20`, in original order, and return the first matching object or null.
The second field is not renamed to a guessed gameplay concept.

## Source ownership, not a guessed entity cache

The original owners remain intact:

- `0x1aed48` clears the thirty object pointers and associated tables.
- `0x1aee1c` publishes the special slot zero.
- `0x1aee28` registers an object in the first free slot 1..29.
- `0x1aeedc` allocates the 432-byte object and calls its constructor
  `0x1b3fdc -> 0x1b4000`, including ID, animation state and position fields.
- `0x1aee6c` removes a pointer after original cleanup and clears its slot.

There are 62 direct retail JALs to the ID lookup. Concrete retained consumers
include `0x13e610` and `0x13f048` in dialogue-object positioning: the selected
object continues through the original position/anchor calculations. The
secondary lookup is called at `0x1935a0`; its script continuation updates scale
fields +204/+208. All caller bytes and both complete query bodies are bound to
the original supplied ELF. This does not claim the surrounding dialogue,
animation, script or scene lifecycle has already been rewritten.

The native path reads current pointers and keys on every call. It creates no
persistent host registry or stale mirror, does not take ownership of allocation,
and does not infer validity from object type. Duplicate IDs, signed comparison,
empty slots and early first-match ordering retain original semantics. Entries
after a match are not inspected; unsupported pointers encountered before it
fall back without changing CPU or RAM.

## Compatibility and delivery

The existing source-bound resource/native-leaf stage injects both calls at the
original function entries. A native success returns to the original caller;
unknown state, modified code, watched memory or insufficient instruction budget
uses the complete original AOT. Internal resume labels remain original.
The helper preserves full registers, return PC and virtual cycle charge, with no
new memory writes or serialized state. Native code does the search; the small
register-retirement adapter preserves the old caller contract.

`at1_scene_registry.hpp` is header-only and included by the actual generated unit.
Canonical/runtime mirrors, resource adapter receipts, Windows staging and SOURCE
export inventories include it. Full transformation validates both complete AOT
bodies, ELF byte hashes, entry dispatches and three concrete caller instructions.

Tests execute original and production-instrumented AOT, comparing CPU, RAM,
budget and scheduling at every return/yield. Separate live-table cases cover
registration, removal/reuse and unchanged first-match behavior. These are CPU
and source-delivery checks, not a booted Windows game or a frame-rate claim.

Result: the actual AOT differential passed ASan/UBSan (**456 cases, 2,682 checks,
226 accepted native queries**), including low-budget resumes and first-match
behavior with invalid later pointers. The lifecycle fixture executes original
registration functions; removal/key/slot reuse is exercised by live table
mutations, not by claiming the complete original cleanup subsystem ran.
The full production resource transform emitted all nine hooks, verified its
adapter inventory and restored the scene unit byte-for-byte through the inverse.
