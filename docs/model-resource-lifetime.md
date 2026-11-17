# Original model extent and lifetime prerequisite

This ledger is dormant: no production constructor/loader/free hooks call it yet.
It does not arm model transport, permit rendering/input, or prove callback graph,
DMA job ownership, post-relocation content integrity, clipping or frame ACK.

The production `Ledger` alias authenticates the exact decoded 17456-byte original
red/green/blue/purple Grathnode resources with SHA-256 before relocation. Hashes
are metadata only; no original bytes are included. Unknown/modified models fail
recognition without replacing or modifying the game's resource data.

Four bounded slots correspond to the source Shop preview's 608-byte objects.
Each constructor/reset gets a monotonic generation. Loader completion, source
ready, lookup, retirement, free and clear cannot reuse an older completion token.
Allocation extents must fit RAM and may not overlap the Shop object/owner region
or another tracked resource. Source ready checks the actual base/type/presence
and a relocated root inside the authenticated load extent. These checks record
load provenance and lifetime, not continuing model-data immutability.

The original `14fda8` destructor frees object+76 but leaves object+596 nonzero.
Presence is therefore NOT a lifetime witness. Retire invalidates before the
source destructor, and an observed free invalidates the tracked extent even if
RAM retains the same fields. Reusing the object and resource address requires a
new successful authenticated constructor generation.

Before loader completion an allocation base is unknown. Any observed free
conservatively revokes pending construction tokens. This can reject legitimate
constructor temporary frees; allocator provenance and actual loader hooks are
not yet qualified. Caller-supplied owner/lifetime epochs are not authorization.
Actual source observers must establish and invalidate those epochs.

## Checked boundaries

- Synthetic ASan/UBSan lifecycle tests include wrong epoch, rejected identity,
  overlapping allocation, out-of-RAM extents, retired-but-present objects,
  free-before-loaded, free-before-ready, address reuse, stale completion and clear.
  A test-only identity policy supplies synthetic bytes; the production alias
  always uses the four exact original hashes.
- SHA-256 tests include known short/padding-boundary vectors. Optional private
  originals exercise strict identity and mutation rejection for all four models.
- Private integration executed original constructor/reset, loader-return seam,
  relocation, destructor and model free using authenticated original models.
  Resource I/O and allocator boundaries were supplied explicitly. This is not
  execution of the complete original loader or a live game allocation trace.
- A private four-instance test constructed four distinct original resources,
  checked their live ledger entries through original `1505e8 -> 14fe1c` list
  generation, then retired/freed all four despite stale presence and reconstructed
  the first at the same addresses. Its outer Shop frames were controlled and
  `1500b8` draw body was omitted. No full-frame/occlusion claim follows.
