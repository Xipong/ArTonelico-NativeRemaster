# Decoded resource provider boundary

`ResourceProviderView` separates logical-name lookup and immutable decoded-byte
access from the concrete package loader. `Session::prepare` and `finish` now read
through that boundary. The sole gameplay owner/backend is still its original
`Package` member. There is no filesystem lookup, new format, loader hook, option,
hot reload or backend selection in this refactor.

The view borrows an lvalue owner and carries two read callbacks. It cannot bind a
temporary owner. It does not allocate, perform IO, own guest memory or change the
Package object layout through a virtual base/vtable. Its lifetime must not exceed
the owner's configuration epoch. Lookup misses and out-of-range ordinals keep
the existing null/empty behavior; valid ordinals return the same byte spans.

The existing source/format/ELF admission remains inside Package/Session. Its
configuration guard prohibits reconfiguration with pending guest allocations.
The guest allocator/free still owns returned memory. After prepare succeeds,
finish must read the same immutable bytes; a post-allocation mismatch remains
fatal, not a fallback that allocates twice. Existing savestate fields, package
identity, source catalog publication, decode and cache behavior are unchanged.

The interface reads by logical name and ordinal, not ISO sector offsets. Asset
metadata still retains legacy coordinates as provenance for the original package;
this does not require a future PC filesystem provider to reproduce a console
image. Future filesystem/import backends need their own identity, bounded format
validation, immutable snapshot ownership and save-state compatibility review.
They are not silently enabled here. Original data stays a separate reference.

Validation extends the existing real C++ Package/Session fixture: provider misses,
ordinal bounds, metadata and payload pointer equality, temporary-owner rejection,
plus existing malformed-package/fallback/heap-handoff/state tests. The controlled
allocator completion is not a live AOT allocator or a game/GPU run. No original
assets are added to the repository.
