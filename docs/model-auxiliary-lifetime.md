# Diagnostic model auxiliary allocation lifetimes

This checkpoint does **not** arm model transport, enable widescreen Shop mouse,
or grant ownership of a queued DMA job. The new helper has no production caller.
It prepares a bounded evidence interface for a future qualified source observer.
Original rendering and resource loading remain unchanged.

## Pending authenticated load provenance

`model_resource::Ledger::constructing(token, epoch)` returns an extent only in
the authenticated **loaded**, not yet ready, stage. The source Session exposes
that extent only while its qualified initialization is active, its current token
matches, and the pinned source spans currently match. Reset, retire, free and
root-end follow the existing invalidation paths. Completion clears the pending
token. This is load provenance, not post-relocation immutability, successful
constructor completion or asynchronous allocator liveness.

A private original-source probe uses the real instrumented constructors and this
accessor to link auxiliary requests to the authenticated resource generation.
It subsequently compares the collection identity with the completed source
receipt. Outer Shop stack frames, I/O, allocator and pool generation remain
controlled fixture inputs. Retire/free/clear/source-drift negative probes refuse
pending provenance. This is not a recovered full Shop initialization trace.

## Narrow auxiliary layout

The four authenticated preview resources observed through original constructors
have five allocations, in this order (return PC, byte count):

* `150c48`, `3b30`: replacement vertex block
* `150fa8`, `10`: first pointer array
* `150fc0`, `10`: second pointer array
* `151080`, `ea0`: first element buffer
* `1510b0`, `4e0`: second element buffer

All use 16-byte alignment. These sizes are deliberately restricted to the four
reviewed resources; this is not a general model-format implementation.

The fixed four-slot helper checks order, sizes, alignment, bounded RAM extents,
non-overlap with the pool, owning objects, original models and other observed
allocations. Completion and lookup validate object fields and both pointer-array
links. Mutable vertex and matrix contents are not hashed or frozen by this
receipt. Unknown frees during collection revoke pending evidence; known model
or auxiliary frees revoke its receipt. A pool interior free clears the bank.
A qualified pool reset/reconfiguration must separately invalidate or rebind it.

Each `begin` returns a monotonically generated collection ticket. Allocation and
completion require that ticket, not just a repeated resource identity. Delayed
callbacks cannot populate a restarted collection or a clear/rebound collection.
The caller must obtain resource and pool identities from qualified lifetime
observers; passing guessed IDs does not create source authorization.

## Evidence and limits

The public sanitizer fixture covers topology changes, overlaps, generation
mismatch, stale tickets, out-of-order allocation, restart/rebind and frees.
The existing source-hook fixture now exercises the pending accessor, including
private-original lifecycle checks when the optional inputs are supplied.

Private source experiments also execute all four original constructors, then
original list submission and destructors. All 20 auxiliary allocations match
the recorded requests. Each destructor frees its five auxiliaries plus the
original resource and clears `object+96`, but leaves `object+596` nonzero.
Presence alone must therefore never certify a live resource. The shared session
pool survives those destructors and has a separate lifetime.

Original `32cba0` can reset the pool and `32d100` can reinitialize its allocator
without a heap free. Separate source-observer research verifies those revoke a
pool receipt. That pool observer is not delivered here; source authorization,
callback graph integrity, exclusive queued work, actual worker consumption,
complete scene occlusion and input ACK admission remain outstanding.

No original model, atlas, disc, executable or generated AOT bytes are included.
