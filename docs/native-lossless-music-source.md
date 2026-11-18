# Lossless music source boundary

`ps2::iop::native_music::LosslessMusicCatalog` is a bounded file-backed producer,
not an audio device, decoder replacement, or proof of full native playback.

## Contract

- Register explicit `(archive ordinal, member ordinal)` keys with `add`; never
  infer music identity from an ADXT/IOP pointer, file basename, or encounter order.
- Input: ordinary little-endian RIFF/WAVE or native FLAC, PCM16 or PCM24, two channels, 48000 Hz. The existing game mixer
  still receives PCM16; PCM24 sources use the explicit conversion described below. Unknown
  padded chunks are skipped. Duplicate format/data chunks, impossible lengths,
  truncated data, invalid loops and other codecs/formats are rejected.
- Loop points are source frame offsets `[begin,end)`. A playback offset starts
  at frame zero, plays the intro, then wraps at end to begin. No crossfade,
  interpolation, gain, independent-channel processing, or extra compression.
- `replace(key, absolute_frame_offset, left, right)` stages a whole bounded block
  before touching destinations. Missing tracks, EOF without a loop, overlapping
  outputs, oversized blocks and file errors return false, leaving original
  decoded PCM untouched. The maximum block is 8192 stereo frames.
- A lifecycle consumer must validate the original channel count/sample rate,
  own generation/reset/seek/playback position, and apply existing volume,
  transitions and stop/pause behavior. Advance replacement position only when
  the original block is actually consumed, not merely decoded or polled.
- The catalog holds file handles and streams only the requested block. Use on a
  serialized producer thread, never a real-time device callback. Registration
  is a setup action. `clear` releases handles. Concurrent edits of music files
  are unsupported; stop playback and reload the catalog to replace files.

Keeping the left/right sample pair unchanged preserves the source's phase
relationship. This is not a Dolby decoder/certification and does not manufacture
surround channels. Lossless playback cannot restore detail already lost in the
original compressed assets; higher-quality replacement tracks need better source
recordings. A file named HD does not establish source quality.

## Evidence and limits

`python tests/test_native_lossless_music.py` compiles the implementation with
C++20, warnings-as-errors and UBSan. Synthetic fixtures cover exact PCM values
(including -32768/32767 and anti-phase pairs), seek/loop boundaries, maximal
64-bit playback offsets, truncation at every file byte, unsupported format
fields, malformed chunks, late I/O failure, missing IDs, duplicate registration,
finite EOF and all-or-nothing fallback. No game/music assets are committed.

PCM24/float, sample-rate conversion, replacement
pack UI, live device listening, save-state integration and whole-game validation
are not provided by this source module. Integration evidence belongs to its real
lifecycle consumer; a passing source unit test is not evidence of game playback.

## Manifest

`load_manifest(path)` atomically replaces the catalog only if every row validates.
The format is deliberately dependency-free, with decimal IDs and frame positions:

```text
AT1_LOSSLESS_MUSIC_V1
# archive member relative-file loop-begin loop-end
7 17 "music/battle.wav" 48000 480000
7 18 "music/victory.wav" - -
```

The example IDs/loop values are illustrative, not verified game mappings. Rows
may be comments beginning `#` or empty; LF and CRLF are supported. An optional
UTF-8 BOM at the start of the V1/V2 header is accepted for Windows editors.
Filenames are strictly validated UTF-8 on all platforms, including Linux. Quote filenames
with spaces. Both `-` tokens mean no loop. Files must exist beneath the manifest's
directory after canonical/symlink resolution; absolute paths and parent traversal
are rejected. Limits: 1 MiB manifest, 4096 entries, 4096 bytes per row (excluding CRLF). Missing
files, duplicate keys, incompatible WAV/FLAC files and malformed rows reject the whole load,
preserving the previously registered catalog. Input files must not be modified
concurrently with loading/playback. Manifest parsing runs only at setup. The actual stream is bounded as well as its
initial file size: a row retains at most 4097 bytes, and reading stops beyond
1 MiB even if the file grows after the size check. Read errors, oversized or malformed
loads keep the old catalog and revision intact; no source PCM or clock changes.

## FLAC source

Native FLAC uses the unmodified, commit-pinned official `mackron/dr_libs`
`dr_flac` decoder under its MIT-0 option (see `third_party/dr_flac`). It uses the
same manifest, metadata, revision invalidation, frame-offset and loop contracts
as WAV, so the existing lossless streamer/Session consumer needs no format branch.
Detection uses file magic, not the filename extension. Ogg FLAC is not enabled.

Only 16-bit stereo 48000-Hz input is accepted. 24-bit, mono, alternate sample
rates and unspecified total frame counts are rejected, not silently converted.
Registration probes the first physical frame with CRC checking; setup work is
bounded rather than decoding every full track. Playback decodes requested chunks
and verifies physical frame numbers, size, format and exact sample position.
A late corrupt/truncated frame or a decoder CRC-skip fails the entire requested
chunk without changing either output channel, retaining the original source.
Seeks undergo the same strict position checks. Native sample pairs are returned unchanged; there is no extra
lossy compression or postprocessing. A FLAC file is losslessly compressed storage,
not a claim that its recording has higher source quality.

The FFmpeg-generated synthetic FLAC acceptance test compares exact planar samples
against the corresponding WAV across sequential/random seeks and repeated loops,
including the maximal 64-bit playback offset. It rejects malformed/truncated/
CRC-corrupted input, 24-bit sources, mono and 44100-Hz sources, and checks failure
does not mutate catalog revision. Tests generate fixtures locally; none are game
assets. Live-game listening and Dolby certification remain unverified.

## Bounded open-source cache

Registration probes and closes each source instead of retaining a decoder/file
handle per catalog row. Producer reads keep at most four active source readers,
with least-recently-used eviction. A large manifest therefore does not retain
hundreds of FLAC decoder buffers or file descriptors. Registration can temporarily
hold one additional probe while the existing catalog remains intact.

Reopening happens only on the serialized producer path, never the device audio
callback. It checks the canonical path, file size and modification time captured
at admission; FLAC rate/channel/depth/length metadata is checked again. A changed,
missing or inaccessible evicted file yields unchanged-output fallback. These
checks detect ordinary edits; they are not cryptographic authentication. Keep pack
files immutable during playback, including files already open in the cache.
Reload the manifest explicitly after editing a pack. `describe()` stays I/O-free;
`active_reader_count()` exposes the bounded cache size for diagnostics.

Manifest paths are interpreted as UTF-8, including Russian/Japanese filenames on
Windows. The optional `load_manifest(..., error)` output gives a line-numbered
reason while preserving the prior catalog/revision on failure. `tracks()` returns
I/O-free metadata snapshots for the runtime's `--check-music-pack` diagnostic.

## Sample-aligned album windows (V2)

An HD source can contain extra silence, intro or outro without physically cutting
or transcoding it. Use the V2 manifest, which appends two required fields to every
row: physical `source-begin source-end` in stereo sample frames, end-exclusive.
Use `- -` for the whole file. V1 remains unchanged.

```text
AT1_LOSSLESS_MUSIC_V2
0 17 "album/song.flac" - - 48000 2880000
```

This illustrative row selects 2,832,000 frames starting one second into the file.
It is not a verified game member mapping. The admitted original game header must
still match that exact window length and 48 kHz rate. Loop coordinates, when used
by the standalone native source, are relative to the selected window. Game ADX loop replacement remains disabled by default. The separately opt-in
[source-bound loop path](native-lossless-game.md#experimental-source-bound-loops-disabled-by-default)
requires exact original loop points and block-aligned geometry, including V2 rows.

The game PCM hook reads `source-begin + original logical frame offset`; both
channels use the same integer position. No second player, new clock, stretching,
normalization, resampling or zero padding is introduced. Original pause, stop,
gain, rings and final-tail bookkeeping are unchanged. A failed read retains the
original decoded PCM, and an invalid V2 load preserves the previous catalog.

A matching duration alone does not align an album arrangement with the game.
Choose the offset from a verified source/cue comparison; unrelated edits or tempo
changes require other treatment. The existing pack checker reports the selected
logical frame count, not the full physical album length. Source format is PCM16/24 stereo/48 kHz; high-bit-depth/high-rate device output
is not claimed.

Tests exercise a nonzero window through original AOT completion for WAV and FLAC,
including ring wraps and a partial final block, with all non-PCM guest state equal
to original execution. This is not a live-game listening qualification.

## Bounded decoded FLAC pages

Each active FLAC reader lazily keeps two 4096-frame PCM16 stereo pages. They are
shared by reads of that catalog track, not by guest handles or source clocks.
Alternating cue cursors within those pages reuse the exact decoded samples instead
of repeatedly seeking/decompressing the same FLAC range. Other offsets still use
the checked native decoder. No interpolation, resampling, channel mixing or
independent playback cursor is introduced.

The catalog's four-reader cap also bounds retained page PCM to 128 KiB. Registration
probes do not allocate pages. Reader eviction, clear/reload and explicit close free
them. Each fill stays inside the selected V2 source window and playback loop end;
unused album material after that end is not prefetched. WAV continues using its
existing sequential stream buffer. Reads still run only on the serialized producer,
not the audio device callback.

A fill verifies the full prefetched range before caching it. Corruption in that
range can therefore trigger original fallback earlier than a one-block read;
caller PCM is never partially committed. Editing active source files remains
unsupported: stop playback and reload the pack. The full PCM preflight bypasses
these playback pages and still scans the entire selected window, including tail
material after a loop end.

The UBSan fixture checks 200 alternating reads without movement of the native
FLAC decoder cursor, exact stereo samples, range limits, eviction and release.
Existing WAV/FLAC parity, corrupted-frame fallback, source-window/loop and deep
preflight tests remain the acceptance boundary. No measured live-game speedup or
elimination of storage stalls is claimed.


## 24-bit pack sources, existing 16-bit mixer

HD packs may now use ordinary packed PCM24 RIFF/WAV, exact PCM24
WAVE_FORMAT_EXTENSIBLE FL/FR, and native FLAC24 at stereo 48 kHz. This removes the
need to preconvert those files manually. Float WAV, 24-valid-in-32-bit containers,
other sample rates and channel layouts remain rejected rather than reinterpreted.

The native reader converts source24 to the existing PCM16 game mixer using
round-to-nearest, ties-to-even, with saturation only when rounding positive full
scale beyond 32767. Widened integer arithmetic avoids signed-shift and minimum
integer overflow. Both channels use the same stateless rule and frame position;
there is no crossfeed, resampling, per-channel noise, dither, normalization or new
playback clock. Quantization discards eight source bits: this is **not lossless
24-bit playback or a 24-bit device path**. PCM16 input remains sample-exact.

The checker reports `source_bits`, `mixer_bits:16` and `precision_conversion` for
each track, including deep preflight. Full decode verification does not establish
lossless end-to-end output, correct game binding, loop qualification or subjective
quality. Existing experimental game-loop replacement remains default off.

WAV/FLAC24 share the bounded source-window, cache and transactional original-PCM
fallback. Tests cover signed extrema, even/odd half-way rounding, opposite/identical
channels, packed/extensible/data-before-format WAV, FLAC cache/seek, window/loops,
truncation and unchanged caller PCM. Pinned original AOT completion tests admit
nonzero low bits from WAV/FLAC24 album windows, match expected converted PCM and
all original non-PCM state through partial tails and ring wraps. These component
proofs are not live Windows/game listening qualification.

## V3 pack policy for source-bound loops

V3 uses the same columns as V2 and opts the selected pack in to source-bound
loop replacement. Use `- -` for the source window when the entire WAV or FLAC
matches the retail cue's full length. For example, an authored whole-file
replacement for `wm_orika02.adx` uses this row:

```text
AT1_LOSSLESS_MUSIC_V3
0 85 "wm_orika02.flac" 114848 2418848 - -
```

The game still verifies the actual ADX header and binds the original
completion, queue and repeat callbacks before it substitutes PCM. See the
[installed cue tool](music-pack-source-authoring.md) to generate the manifest.
