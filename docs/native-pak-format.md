# Typed AT1PAK01 boundary

`Pak::open` now consumes a checked `pak_format::Header` and `BlockExtent`, rather
than interpreting wire fields and repeating geometry in its file/cache logic.
The bounded fixed-width decoders are the only metadata byte-offset boundary.
They perform endian-independent reads, reject malformed geometry before index
allocation, and validate canonical sparse/nonzero extents before publication.
The production disc, CDVD and bootstrap consumers still use this same Pak.

This is an architectural cleanup of the existing native data reader, not an
emulator replacement or a new container format. The protocol geometry (128-byte
header, 16-byte extents, 2048-byte sectors, 65536-byte blocks), 16 GiB admission
policy, CRC, sparse-zero behavior, cache snapshots and error strings are kept.
SHA provenance is not mistaken for loaded executable authentication. No game
assets, source package or save data need regeneration. Runtime mirrors are exact.

Validation:
- 35 existing production Pak/disc/CDVD/bootstrap and invalid-container tests pass,
  including 2048 random unaligned reads and 19 malformed metadata variants.
- 5 typed-boundary/mirror/pinned-span tests pass under ASan/UBSan
  (`ASAN_OPTIONS=detect_leaks=0 AT1_FILE_IO_SANITIZE=1`); LSan itself cannot run
  under this workspace's ptrace supervisor.
- New boundary fixture checks unaligned input, partial last block, 16 GiB maximum,
  UINT64 overflow refusal, provenance versus reserved bytes and extent bounds.

Reproduce with `pytest tests/test_pak_format.py tests/test_native_pak_spans.py`.
Existing `test_game_data.py` uses `AT1_RUNTIME` for the runtime source tree.
The unrelated importer free-space test and host-main source-identity inspection
were excluded in this focused fixture. This does not claim a Windows/game run.
