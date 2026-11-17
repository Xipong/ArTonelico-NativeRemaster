# Private lossless reader module

The existing WAV/FLAC `Source` and decoder RAII closer now live in the private
`native_lossless_reader.inc`, included once inside the catalog's original
anonymous namespace. This is a byte-preserving move, not a second library,
player, resource resolver, owner or thread.

The reader continues to own the file/decoder handle, remembered file identity,
contiguous WAV byte-read position, two bounded FLAC PCM pages, decoding precision
and source-window metadata. Its reopen/close/seek/failure behavior is unchanged.
The catalog still owns track identity, manifest transactions, revision, reader
activation/LRU limit, logical loop mapping and transactional stereo publication.
Existing producer leases and clocks remain above the catalog. A future generic
resource byte provider belongs below decoding; this module introduces none.

Public API, compile target, 48 kHz stereo admission, PCM16/24 conversion,
cache sizing, cursor behavior and original fallback are unchanged. The existing
implementation is reconstructed exactly by a migration hash, and an isolated
copy of the real translation unit is compared with its expanded form for public
symbols. Omitting the private dependency must fail compilation. Builder and
source-package inventories authenticate the fragment alongside the decoder;
tests execute the actual binding/inventory checks for drift or absence.

Existing synthetic WAV/FLAC, source-window, manifest, seek, cache and rounding
regressions cover the same implementation. These bounded tests are not a game
build or live playback qualification. No original game/media bytes are included.
