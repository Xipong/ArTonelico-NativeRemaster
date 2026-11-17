# Input source profiles

`tools/input_source_profiles.py` is the shared, ordered inventory used by the
pointer/recipe/battle receipt producers and Windows driver's staged-file maps.
The keyboard producer continues using the public desktop alias. Existing public
constants remain available, so this is not a migration of every test runner.

The profiles remain distinct:

- EVD: the four pointer/runtime files.
- Desktop: existing proven adapters and their support headers.
- Recipe desktop: Desktop plus the already-bound Shop pair.
- Recipe standalone: only the recipe module pair, default-inert.
- Battle: its module pair; kernel/setter bindings remain separately validated.

Producer order and builder insertion order were historically different. Both are
preserved explicitly. Returned staged maps are fresh dictionaries; changing a
consumer's map cannot mutate the shared tuples. The manifest has no device,
source-lifetime, action, geometry, compatibility or runtime policy. It is not a
translation-unit list and does not grant input to another screen.

The driver and the pointer, recipe and battle producers load their sibling helper by file path, so absolute-path imports do not
require modifying `sys.path`. Missing or symlinked helpers fail explicitly. SOURCE
exports include the helper and reject an archive missing it when archived
consumer code actually imports or loads it. Historical self-contained scripts
and opaque old fixture names do not acquire a dependency. Its bytes are covered by the archive inventory hash. The existing native-slice tool inventory is unchanged. PLAYER receipt
schema and the existing rule that later build-driver edits do not invalidate an
already-built payload are unchanged. This is not a claim of complete transitive
build-tool attestation.

Tests retain an independent pre-refactor inventory, compare all source and
staged profiles including order, execute actual receipt construction against
invented source bytes, and check a relocated SOURCE build-driver import. ELF and
generated-game transformations are explicit fixture boundaries; no game assets,
full Windows build or live gameplay are involved. SOURCE removal and post-hash
byte corruption are refused. The full direct/indirect input test-runner inventory
was checked before this first migration; those translation-unit lists remain
unchanged for a later, separately verified step.

The pointer producer previously had no module-search-path dependency when loaded
with `spec_from_file_location`. Its initial manifest import accidentally broke
that existing standalone path. Explicit sibling loaders restore this path and avoid adding the same manifest dependency to recipe/battle consumers with preloaded fastboot modules, without
changing `sys.path`, public source tuples, or adapter behavior. Recipe and battle
producers retain their pre-existing fastboot/tool import requirements.
