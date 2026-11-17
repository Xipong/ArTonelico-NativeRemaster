# Positional bytes below resource policy

`tools/asset_byte_source.py` supplies the existing `asset_directory.export`
importer with source digest reads and selected encoded asset extents. Both use
the same owned descriptor, without reopening a source pathname after hashing.
Catalog identity checks, LZR decoding, asset-size bounds, destination staging
and atomic publication remain importer policy. It is not connected to gameplay, Package,
DirectorySnapshot, audio clocks, decoder caches, source-window leases or native
replacement authorization. Successful import manifest and asset bytes are
unchanged; source metadata changes now cause conservative rejection before
reading further. DirectorySnapshot and other existing consumers are unchanged.

`FileByteSource(directory_fd, relative_name)` borrows the directory capability
only to open an ordinary no-follow file using the existing `asset_filesystem`
helper. It then owns its file descriptor until explicit `close()` or context
exit. The caller must keep the borrowed directory descriptor valid for the
constructor call. Handles cannot be copied. Close is idempotent and serialized
with reads; consumers own returned immutable `bytes` independently of the handle.

`read_at(offset, count)` uses positional IO rather than changing a shared seek
cursor. It requires an exact range within the size observed at open, limits one
allocation/read request to 1 MiB, and admits files up to 16 GiB without loading
them whole. Zero-length reads at the observed end are valid. Short syscall reads
are completed; unexpected EOF, detected mutation, and IO errors return no partial
result and invalidate the handle. Multiple reads and close serialize on a lock.

The descriptor pins an open inode, **not immutable content**. Renaming/replacing a
pathname cannot silently retarget the handle. Metadata changes before or after a
read cause rejection, but a metadata stamp is not a cryptographic digest or an
atomic snapshot against concurrent/hostile writers. Even a successful read is
only observed bytes. Callers needing authenticated immutable content must capture
and validate it under a separate resource/snapshot policy. File size and metadata
are not catalog identity, format validity, or permission to render/play bytes.

Linux/WSL only, through the existing secure opener and `os.pread`. Native Windows
IO is not implemented or tested. Tests simulate the unsupported-platform guard
and verify import refuses before destination writes; that is not a Windows run.
There is no claim of Deck/streaming performance
and no playback timing, asynchronous scheduling or prefetch policy.

Tests use only synthetic data: range parity, bounded allocations, short reads,
mutation rejection, pathname replacement, no-follow traversal, failure cleanup,
owned result lifetime, and deterministic read-versus-close interleaving. No game
assets are distributed. Existing importer identity/LZR, path-race, no-clobber
and failure-cleanup cases remain covered alongside integrated exact manifest
and asset parity, source replacement/mutation, and descriptor closure checks.
Large RPK sources are read in bounded chunks; each selected encoded asset is
still materialized under the existing 64 MiB limit for LZR and digest checks.
This does not implement a streaming decoder or unlimited-media importer.

Source bundles already collect `tools/*.py`; this new dependency must accompany
`asset_directory.py` in any ad hoc tool copy. No player/runtime inventory changes.
