# Directory-layout PLAYER resources

`package_port.py --native-resources IMPORT --native-resources-layout directory`
exports the already selected and compiled-bound `IMPORT/fonts.at1res` into
`game-data/fonts.at1res/index.at1res` and fixed eight-digit ordinal `.bin` files.
The default remains the original single blob and its existing archive contract.
SOURCE exports still contain no game resources. This does not load arbitrary
edited files, hot-reload resources, or relax the generated compiled binding.
Changes still require the explicit edit/rebind producer and a matching rebuild.

The existing `resource_directory.split_bytes` checks the captured selected blob
and each payload. The exporter owns these bytes rather than reopening a mutable
input directory while writing its archive. A new
`at1-native-resources-directory-v1` record keeps the original resource producer
identity and records the layout helpers separately. The verifier requires exact
index/ordinal membership, forbids a simultaneous blob, bounds reads before
allocation, validates sequential extents and payload hashes, and reconstructs
the selected blob digest. Rehashing archive file maps does not authorize a new
compiled resource. As with existing receipts, this is consistency, not signed
artifact authenticity against coordinated changes to all trust inputs.

The existing host path and `Session::configure` consume this layout without a
runtime change. Tests use actual prepare/ZIP/verify and a fresh, exclusively
created extracted resource directory with the real generated header and Session
prepare/finish. The executable packaging fixture is synthetic; it is not a full
PLAYER build, live scene/GPU demonstration, or Windows execution result.
No production extraction API or destructive overwrite is added. General archive
extraction remains the user's existing tool. Python ZIP layout uses portable
fixed names; native Windows execution is not tested. The standalone atomic
split publisher remains Linux/WSL-only, while export uses its pure byte splitter.
