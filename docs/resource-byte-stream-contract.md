# Resource bytes, inspection and future streaming

This is an architectural contract, not a new gameplay backend. The existing
Package remains the owning runtime provider; the standalone directory importer
is tooling only. Neither asset names nor inspection metadata authorize a GPU
resource or guest allocation.

## Byte-only inspection

TIM2 envelope inspection accepts an already-owned byte buffer. It performs no
file access, decompression, lookup, caching, native allocation or renderer calls.
The asset-registry compatibility wrapper supplies the existing FormatError type.
Its dictionary keys, unsupported-layout result and error messages remain unchanged.
No pixel decode, mip synthesis or texture replacement is introduced.

Identity/authentication belongs to the caller. A successful TIM2 envelope parse
is not a source identity, pixel decoder success or proof of GPU layout. Original
index/catalog code retains its source binding and LZR size/digest checks.

## Streaming contract for large media (not implemented)

The immutable DirectorySnapshot is bounded to 64 MiB per asset and 128 MiB total.
Large IPU/SFD files must not be enabled by quietly lifting those limits. A future
stream provider needs an owning lease and an explicit bounded read-at API:

- Acquisition resolves a known logical identity and returns owner/generation,
  verified extent and access policy. Miss, unavailable and malformed are distinct.
- A read is offset/count bounded with overflow-safe subtraction. It returns an
  owned bounded chunk or an explicit short-read/IO/cancel/stale-generation result.
  It must never expose a temporary borrowed buffer to an asynchronous decoder.
- No shared seek cursor: concurrent reads use positional access or serialization.
  Closing/cancelling a lease cannot race with queued workers and destroy its handle.
- A pinned file descriptor prevents path replacement from retargeting reads, but
  DOES NOT make file content immutable. Metadata/mtime checks alone do not prove
  immutability either. A verified private copy or authenticated chunk hashes with
  a trusted complete manifest are required for that claim. Otherwise the contract
  must explicitly expose a mutable stream and invalidate dependent decode state.
- Decode state is per stream/generation. A seek/reset drains or rejects stale work;
  old queued chunks cannot be consumed by a newly opened same-name stream.
- Format adapters own codec-specific seek/preroll and EOF semantics; generic byte
  providers cannot assume media frames align with files, sectors or chunks.
- Save-state restoration must reopen/revalidate identity and decoder position, or
  explicitly reject restoration. A host file handle is not a durable state token.

The next implementation must test missing/truncated/replaced/in-place-mutated
sources, concurrent read/close, stale jobs, offset overflow, bounded allocation,
short reads, seek generations and original fallback. No streaming implementation
or direct gameplay file reads are supplied by this refactor.

## Delivery and validation

The build's resource adapter input inventory binds the extracted parser. Current
source-package provenance includes `tools/at1_tim2.py` when its byte-bound registry
imports that module. A legacy standalone registry retains its earlier dependency
closure. Player archives do not execute these Python tools; their historical
standalone-registry receipts remain readable. Source archives additionally compare
the declared closure against the actual archived registry and retain the existing
file hash/size checks. This is dependency completeness, not code authentication.

Focused tests pin the extracted parser body to the published original AST (only
the exception constructor is parameterized), verify exact multi-picture metadata,
unsupported variants and error strings/types, and execute the actual source ZIP
inventory branch for legacy/current registries. Existing EVD/resource tests remain
separate regression coverage. A private original TIM2 metadata comparison is not
pixel decoding or a live rendering test; no original payload is bundled.
