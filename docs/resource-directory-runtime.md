# Direct native resource directory at the existing cold-boot consumer

Scope is the existing AT1RES TIM2 package (the default font slice), not a general
loader for models, audio, scenes or every entry in the resource registry.

The existing host selects `fonts.at1res` beside the native disc package, or
`game-data/fonts.at1res` relative to the loaded program. It passes that path and
the verified loaded ELF digest to `Session::configure`. That same path can now
be a directory instead of a file. No new launcher switch, renderer option or
runtime polling is introduced. The host's original fallback remains unchanged.

The directory contains `index.at1res` (the exact AT1RES header and rows) and one
fixed ordinal-named decoded payload per row: `00000000.bin`, `00000001.bin`, etc.
Runtime never builds paths from index names. It bounds the index by the compiled
asset count and total byte limit, checks contiguous payload extents and exact
member lengths, then assembles owned bytes and passes them to the **unchanged**
`Package::load_owned` admission. That checks the independent compiled size/SHA,
ELF/source binding, row identities, decoded hashes and TIM2 envelope. Failed or
partial reads disable the optional native package; guest original loading remains
available. Configure still refuses while guest allocations are pending.

This makes actual cold-boot file loading possible, not arbitrary edit acceptance.
Changing a payload without updating the reviewed `PackageBinding` is rejected.
A new compiled binding plus matching new index/payload hashes can admit updated
TIM2 bytes; tests exercise both rejection under the old binding and acceptance
under the updated one, through real Session prepare/finish. The test supplies the
guest allocator completion; it does not execute a game/AOT allocator or GPU.
Files become owned package memory at configure time. Editing them afterwards is
not hot reload and cannot mutate an already published catalog or pending payload.

`tools/resource_directory.py --source INPUT.at1res --output NEW_DIRECTORY
--expected-sha256 REVIEWED_BLOB_SHA` performs a byte-preserving transport split.
The supplied hash is a consistency check, not authority; runtime still uses its
compiled binding. The publisher refuses an existing destination, stages under an
owned no-follow directory capability and publishes atomically without overwrite.
A failed stage is left for review rather than deleting potentially foreign files.
The original package is never modified. Use an extracted/copied game-data tree;
retain the original file separately before placing the resulting directory at the
existing `fonts.at1res` path. The existing PLAYER exporter continues to emit the
normal file package. Directory conversion is an explicit post-export step, not a
new PLAYER schema or a claim of automatic directory distribution.

Runtime rejects directory/member symlinks observed during its checks, nonregular
members, malformed bounds and short/oversized files. Metadata checks are not an
atomic no-follow open: `symlink_status` and the later stream open can race with
replacement. They are not an atomic filesystem snapshot; concurrent hostile filesystem changes are outside the
snapshot guarantee. Full reconstructed bytes must nevertheless pass compiled
content admission before any resource is exposed. Extra directory files are not
read or authoritative. No resource data is written by runtime.

The publisher is Linux/WSL-only. Runtime uses standard C++ filesystem/streams;
Linux CPU tests do not establish a Windows run. No format conversion, generic
resource support, editable PNG, full scene or gameplay acceptance is claimed.
