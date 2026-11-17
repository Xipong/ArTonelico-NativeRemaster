# Discovery metadata is not a byte-ownership lease

This documents existing behavior. No provider, IO, decoder, gameplay admission or
fallback algorithm is changed by this checkpoint.

## Legacy source discovery

`artonelico_resources.Source` discovers the root/FP resource metadata and records
an ELF/RPK/index digest binding during construction. Its later `read(entry)` opens
`RPK.BIN` by pathname again, seeks and checks the returned length. It does not
recompute the initial digest or keep an immutable snapshot of the RPK.

Consequently an atomic path replacement or same-length in-place overwrite can
make a later read return different bytes while `Source.binding` remains unchanged.
The tests deliberately preserve and demonstrate that behavior; they are not a
claim that such bytes have become authorized. An already returned Python `bytes`
value remains its captured value. Truncation retains the existing error. Callers
using this discovery interface must keep the reference source stable for their
operation. Do not treat its startup binding as a per-read immutable/source-owned
lease or silently adapt it into an authenticated streaming backend.

## Owning editable-directory capture

`DirectorySnapshot` is a different tooling contract: one retained no-follow root
handle is used during construction, and completed reads are kept as immutable
`bytes` owned by that snapshot. Subsequent `get` calls do no IO. A replacement or
removal after capture cannot redirect existing captured bytes; a new snapshot can
observe the edit or absence. Missing remains a miss, not an automatic permission
to choose another identity. The caller supplies the original catalog.

This does not make capture an atomic transaction across all files, nor prevent a
concurrent in-place write while an individual file is being read. A pinned handle
only pins the file object, not its content. Captured digest changes say nothing
about texture/script/model validity or safe gameplay use. The current importer and
workspace reports remain Linux/WSL tooling, not native Windows gameplay loaders.

## Boundary for a future PC provider

Keep discovery (logical names, original source offsets and expected digests),
ownership (captured buffer or explicitly mutable/verified stream lease), format
decoding, cache identity, and guest/render publication separate. An identity names
what is requested; it does not alone authorize a byte source, lifetime or render
resource. A future verified stream needs source-generation and content policy,
not just the old `Source.binding`. The existing streaming contract describes
bounded positional reads, immutable-copy/authenticated-chunk alternatives and
stale-job handling; none of those behaviors is implemented here.

Focused synthetic tests cover source path replacement, in-place change, existing
truncation error, old captured bytes and directory snapshot replacement/removal.
They contain no original game assets and do not claim Windows or live-game proof.
