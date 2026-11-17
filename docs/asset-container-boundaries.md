# Asset container boundaries

`tools/at1_pak.py` is the shared Python AT1PAK01 reader used by the existing
importer and bounded audio extractor. Their public `PakReader`, constants and
`read_exact` names remain available, including when the tools are loaded by
`spec_from_file_location` outside `tools/`. The shared sibling is loaded by exact
path without mutating the caller's search path. Keep it beside both tools when
copying these scripts.

The wire decoder was moved without changing its checks or errors. `hashes()`
remains a full physical/logical verification operation; ordinary reads check
only accessed stored-block CRCs. The stored source SHA is not authentication.
The extractor retains its separate disc/ELF/root binding checks. The importer
retains its pinned retail identity and publication rules. Runtime is unchanged.

## What is and is not an editable asset boundary

- AT1PAK01 represents logical ISO sectors in 64 KiB blocks, omitting zero blocks.
  It does not individually compress images or identify resource types.
- ISO9660 provides root files such as the executable and RPK.BIN. Existing boot
  extraction is deliberately narrower than a general recursive ISO extractor.
- `artonelico_resources.py` reads RPK/ELF indices, FP indices and LZR payloads;
  `asset_registry.py` preserves archive ancestry and original ordinals as stable
  asset identities. EVD rebuilding already has a no-op roundtrip boundary.
- Rewriting an AT1PAK from logical bytes is not RPK or ISO rebuilding. Root/FP
  offsets and lengths also occur in executable tables. Moving an archive member
  requires updating all consumers, not only a directory entry.

For a future editable workspace, retain a read-only reference and separate
extracted copies. An overlay should bind archive ancestry/ordinal, original
encoded digest, decoded format and replacement bytes; unknown formats stay
opaque. A repacker needs explicit relocation rules and validation against the
runtime readers. Changing the image is allowed, but the existing strict retail
import policy has not been relaxed by this refactor. No automatic repacker or
new runtime overlay admission is claimed here. No game data is included.

## Checks

`python -m pytest tests/test_pak_boundary.py tests/test_extract_native_audio_modules.py`
checks synthetic sparse/partial blocks, unaligned reads, CRC/metadata failures,
legacy path imports, extractor source bindings and no overwrite. Existing
exporter validation tests continue to exercise the same importer API.

Source-package closure requires `tools/at1_pak.py` when the bundled importer
declares that sibling dependency; older self-contained source importers remain
readable. Newly exported player
provenance uses game-data receipt v2 and records both producer and reader hashes;
the archive verifier still reads v1 receipts from before this refactor. Producer
hashes are provenance records, not signatures or a new trust authority. The
actual producer/ZIP dependency regression is `tests/test_pak_producer.py`.
