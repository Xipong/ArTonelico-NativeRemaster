# PC asset-directory import (standalone tooling)

This standalone importer currently requires Linux or WSL for directory-FD and
atomic no-clobber rename semantics. Native Windows file IO is not implemented.

`tools/asset_directory.py` imports selected catalogued resources into ordinary
editable files. It does not reconstruct ISO/RPK, preserve console image layout,
or enable a new gameplay backend. The original remains a separate reference.

```
python tools/artonelico_resources.py asset-catalog --root reference-disc \
  --profile config/native-resource-profile.json --prefix res/TIM/font/ --out catalog.json
python tools/asset_directory.py --source reference-disc/RPK.BIN \
  --catalog catalog.json --output pc-assets --asset-id at1:<catalog-id>
```

Selection is explicit and repeatable (`--asset-id` more than once). The importer
currently accepts an **extracted RPK reference**, not an ISO/AT1PAK argument.
The shared AT1PAK reader is an earlier container boundary, not yet an integrated
recursive disc importer. Catalog generation with the reviewed profile exposes
nested FP members; without it only discovered root entries are available.

Files use readable archive ancestry and logical names, for example
`assets/Event/377.evd` or
`assets/fpack/font.fp/res/TIM/font/A6_FONT.tm2`. The `.fp` directory name preserves
source ancestry, not a requirement to reconstruct that archive. Stable IDs remain
in `workspace.json`, independent of content changes. Case-colliding and unsafe
Windows/path names are rejected before creating the new directory. Existing
output directories are never overwritten. The output parent must already exist.
All path components are opened through directory handles with no-follow flags;
regular files are checked on their opened descriptors. Export uses a private
hidden staging directory, atomically renames the completion manifest last, then
atomically publishes the directory without replacing a competing destination.
A failed hidden `.at1-import-*` stage is deliberately left for manual review,
not recursively deleted: concurrent directory entries are never blindly removed.
These guarantees do not make the workspace a security boundary against another
malicious process with the same user/administrator authority.

Identity payloads are copied, and LZR payloads use the existing bounded decoder
once during import. Both encoded and decoded sizes/hashes must match the source
catalog. Whole containers and unsupported codecs are refused. No pixel, model,
event-script or animation-format conversion is claimed: TIM2 remains TIM2, EVD
remains EVD, and other decoded payloads remain opaque. Game-format validation and
conversion are separate future adapters, not guessed from filenames.

## Immutable directory read contract

`DirectorySnapshot(directory, source_catalog)` is an isolated **Python tooling**
provider. The caller supplies its trusted source catalog, rather than trusting a
manifest found beside edited files as a new source authority. Every manifest
identity, ancestry, original extent/digest and codec must agree with that catalog.
The directory itself is pinned by one no-follow directory descriptor for the
whole read, so a path rename cannot switch later files to a different directory.
It snapshots known edited files into immutable bytes, at most 64 MiB per file and
128 MiB total. Edits may change size; no sector/console-layout constraint applies.

`get(asset_id)` performs no file IO and returns captured bytes or `None`.
Missing selected files and unknown IDs are misses, so a future owning resolver
can keep its originals. Symlinks, empty/oversized files, manifest drift and unsafe
paths reject construction, not silently redirect reads. Later file changes do
not mutate an existing snapshot. `digests` records the edited snapshot hashes,
separately from original source identities.

This does **not** wire the directory into `Session`, modify guest allocations,
change resource admission or use unverified textures as GPU identities. The
existing runtime package/original fallback remains unchanged. A future C++
filesystem provider must enforce its format/lifetime/save-state contracts before
being selected by gameplay. These files are modifiable infrastructure, not a
claim that the whole game is filesystem-native or all resource formats decoded.

## Verification and privacy

`python -m pytest tests/test_asset_directory.py` covers synthetic identity/LZR
imports, resized edits, immutable snapshots, misses, hash/codec/manifest failures,
path/case collisions, budget bounds, symlink swaps at open, competing output
publication, partial completion markers, retained failed stages, no overwrite
and read-only originals.
Private checks also imported one original EVD and one LZR-compressed TIM2, checked
the decoded catalog hashes and parsed the original EVD. These are importer checks,
not a game or rendering run. No original asset, decoded image, catalog payload,
ELF, disc or private validation directory belongs in the public commit.

## Validation versus byte ownership

`validated_selection(manifest, source_catalog)` is a pure lazy iterator yielding
immutable `(asset_id, filename)` pairs. It owns no file handles, reads no bytes and
never treats successful source validation as proof of edited format semantics.
Inputs must remain unchanged while it is iterated. Whole-selection schema/path/
extent checks precede the first yield. Per-row catalog checks occur immediately
before that row is read, preserving the previous validation/IO/error order.
`DirectorySnapshot` alone owns the directory capability and resulting byte copies;
missing files still miss, other IO failures still fail, and completed snapshots
still perform no IO on `get`. No streaming or gameplay backend is added here.

The standalone tool imports directory capability primitives from
`tools/asset_filesystem.py`. Ship that sibling with `asset_directory.py` and its
existing resource-codec dependencies. The functions remain exported by the old
module as aliases. The adapter owns no persistent/global file handle and changes
no IO algorithm: returned handles/streams are caller-owned, passed directory FDs
are borrowed, and secure staging/manifest policy remains in the importer. This
is Linux/WSL tooling, not native Windows support or a generic audio stream API.
