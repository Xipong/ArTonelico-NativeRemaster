# Native installed SFD streaming

The retail game does **not** open a PC file descriptor for its cutscenes. The
original title caller at `0x002d37d4` selects movie record 35 (`movie/AT_OP01.sfd`).
The common player (`0x0014cfe4`) passes the filename through setup at `0x0014cc18`
to the original movie library and continues polling at `0x0014ce04`. A bounded
retail trace observed the movie library searching `\\MOVIE\\AT_OP01.SFD;1`
then issuing CDVDFSV N command `0x01` to read to EE memory. The first packet was
LSN `1804251`, `365` sectors, destination `0x0143ae80`. The previous PC path
still read those packets via the virtual disc's `Layout::read` even though the
backing bytes had already been installed as separate files. The lookup was
named; the byte transport was not file-relative at the movie consumer.

## Runtime routing

- `disc.cpp` builds an ordered movie catalog from the mounted, validated
  `movies/**/*.SFD` and top-level `movies/*.SFD` entries. It requires the existing
  `matches_retail_index()` guard (SHA-256 of **actual** `disc.at1layout` bytes),
  not a claimed retail hash or a path supplied by the guest. The catalog covers
  102 SFDs in the supported SLPS-25604 import, totaling 1,163,653,120 bytes.
  Reads use the mount's existing read-only, size-checked, no-redirect component
  handles. As with other installed files, only the offline validator checks full
  payload digests; do not modify the installed tree while running.
- `cdvdfsv.cpp::read_to_ee` invokes `disc::read_native_movie` at the existing
  `kJobFsvRead` completion point. An in-file packet becomes one exact
  file-relative read. The guest still sees its original LSN, count, destination,
  delay, status, and RPC completion. No added clock, playback state, file-open
  heuristic, or decoder path is involved.
- For a straddling packet, each movie slice is read from its own file at the
  exact offset. Only slices outside the movie catalog use the old logical view,
  preserving the actual neighboring bytes, including gaps; no EOF padding,
  rounding or truncation is invented. The full request is staged before the
  existing clipping, RAM watch and completion. A short read anywhere publishes
  nothing. Non-movie packets and unbound layouts keep their prior transport.
- No change to original SFD streams, padding, decoder/IPU, subtitles, audio,
  movie selection, skip/cleanup, save format, or installed layout. This is a
  host byte-transport change, not a separate player or a measured speedup.

## Verification

```sh
AT1_INSTALLED_TEST_DATA=/private/game-data AT1_MOVIE_TEST_ISO=/private/retail.iso \
  AT1_FILE_IO_SANITIZE=1 ASAN_OPTIONS=detect_leaks=0 \
  pytest -q -s tests/test_native_movie_stream.py
```

Without local retail inputs the test still exercises the unbound-layout
negative. The private case compares original ISO directory geometry and bounded
ISO bytes with production search/read RPC and scheduled EE publication. It
checks all 102 movie starts and replays eight exact opening packets (1,808,384
bytes, SHA-256 `6e8f504ea7da09848ceac8d1775809f7fc9ff3797c1244b748a625915a9e5525`).
Test-only positioned-read and logical-reader observers distinguish the two paths.
Movie/movie, movie/gap, non-movie/movie, exact EOF, EE clipping, invalid lookup,
forged layout and injected late EOF are covered without changing media. The
opening trace established the original request path and IPU activity. The new
runtime was checked through CPU transport, not an end-to-end playback or subtitle
presentation run.
